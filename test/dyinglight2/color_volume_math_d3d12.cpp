#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <windows.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

std::vector<std::uint8_t> ReadShader(const std::string& path) {
  std::ifstream stream(path, std::ios::binary | std::ios::ate);
  if (!stream) return {};
  const auto bytes = stream.tellg();
  if (bytes <= 0) return {};
  std::vector<std::uint8_t> result(static_cast<std::size_t>(bytes));
  stream.seekg(0, std::ios::beg);
  stream.read(
      reinterpret_cast<char*>(result.data()),
      static_cast<std::streamsize>(bytes));
  return stream.good() ? result : std::vector<std::uint8_t>{};
}

bool WaitForGpu(
    ID3D12CommandQueue* queue,
    ID3D12Fence* fence,
    HANDLE event) {
  constexpr UINT64 fence_value = 1u;
  if (FAILED(queue->Signal(fence, fence_value))) return false;
  if (fence->GetCompletedValue() >= fence_value) return true;
  return SUCCEEDED(fence->SetEventOnCompletion(fence_value, event))
         && WaitForSingleObject(event, 30000) == WAIT_OBJECT_0;
}

D3D12_RESOURCE_DESC BufferDescription(
    UINT64 size,
    D3D12_RESOURCE_FLAGS flags) {
  return {
      .Dimension = D3D12_RESOURCE_DIMENSION_BUFFER,
      .Width = size,
      .Height = 1u,
      .DepthOrArraySize = 1u,
      .MipLevels = 1u,
      .Format = DXGI_FORMAT_UNKNOWN,
      .SampleDesc = {.Count = 1u},
      .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR,
      .Flags = flags,
  };
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: dyinglight2_color_volume_math_d3d12 <shader.cso>\n";
    return 2;
  }
  const auto code = ReadShader(argv[1]);
  if (code.empty()) {
    std::cerr << "failed to read color-volume shader\n";
    return 2;
  }

  ComPtr<IDXGIFactory4> factory;
  ComPtr<IDXGIAdapter> adapter;
  ComPtr<ID3D12Device> device;
  if (FAILED(CreateDXGIFactory2(0u, IID_PPV_ARGS(&factory)))
      || FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)))
      || FAILED(D3D12CreateDevice(
          adapter.Get(),
          D3D_FEATURE_LEVEL_11_0,
          IID_PPV_ARGS(&device)))) {
    std::cerr << "failed to create D3D12 WARP device\n";
    return 3;
  }

  const D3D12_DESCRIPTOR_RANGE range = {
      .RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV,
      .NumDescriptors = 1u,
      .BaseShaderRegister = 0u,
      .RegisterSpace = 0u,
      .OffsetInDescriptorsFromTableStart = 0u,
  };
  const D3D12_ROOT_PARAMETER parameter = {
      .ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE,
      .DescriptorTable = {
          .NumDescriptorRanges = 1u,
          .pDescriptorRanges = &range,
      },
      .ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL,
  };
  const D3D12_ROOT_SIGNATURE_DESC root_description = {
      .NumParameters = 1u,
      .pParameters = &parameter,
  };
  ComPtr<ID3DBlob> root_blob;
  ComPtr<ID3DBlob> root_errors;
  ComPtr<ID3D12RootSignature> root_signature;
  if (FAILED(D3D12SerializeRootSignature(
          &root_description,
          D3D_ROOT_SIGNATURE_VERSION_1,
          &root_blob,
          &root_errors))
      || FAILED(device->CreateRootSignature(
          0u,
          root_blob->GetBufferPointer(),
          root_blob->GetBufferSize(),
          IID_PPV_ARGS(&root_signature)))) {
    if (root_errors) {
      std::cerr.write(
          static_cast<const char*>(root_errors->GetBufferPointer()),
          static_cast<std::streamsize>(root_errors->GetBufferSize()));
    }
    std::cerr << "failed to create root signature\n";
    return 3;
  }

  const D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline_description = {
      .pRootSignature = root_signature.Get(),
      .CS = {
          .pShaderBytecode = code.data(),
          .BytecodeLength = code.size(),
      },
  };
  ComPtr<ID3D12PipelineState> pipeline;
  if (FAILED(device->CreateComputePipelineState(
          &pipeline_description,
          IID_PPV_ARGS(&pipeline)))) {
    std::cerr << "failed to create compute pipeline\n";
    return 3;
  }

  const D3D12_COMMAND_QUEUE_DESC queue_description = {
      .Type = D3D12_COMMAND_LIST_TYPE_COMPUTE,
  };
  ComPtr<ID3D12CommandQueue> queue;
  ComPtr<ID3D12CommandAllocator> allocator;
  ComPtr<ID3D12GraphicsCommandList> command_list;
  if (FAILED(device->CreateCommandQueue(
          &queue_description,
          IID_PPV_ARGS(&queue)))
      || FAILED(device->CreateCommandAllocator(
          D3D12_COMMAND_LIST_TYPE_COMPUTE,
          IID_PPV_ARGS(&allocator)))
      || FAILED(device->CreateCommandList(
          0u,
          D3D12_COMMAND_LIST_TYPE_COMPUTE,
          allocator.Get(),
          pipeline.Get(),
          IID_PPV_ARGS(&command_list)))) {
    std::cerr << "failed to create command objects\n";
    return 3;
  }

  constexpr std::size_t result_count = 360u;
  constexpr UINT64 result_size = sizeof(std::uint32_t) * result_count;
  const D3D12_HEAP_PROPERTIES default_heap = {
      .Type = D3D12_HEAP_TYPE_DEFAULT,
  };
  const D3D12_HEAP_PROPERTIES readback_heap = {
      .Type = D3D12_HEAP_TYPE_READBACK,
  };
  const auto output_description = BufferDescription(
      result_size,
      D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
  const auto readback_description = BufferDescription(
      result_size,
      D3D12_RESOURCE_FLAG_NONE);
  ComPtr<ID3D12Resource> output;
  ComPtr<ID3D12Resource> readback;
  if (FAILED(device->CreateCommittedResource(
          &default_heap,
          D3D12_HEAP_FLAG_NONE,
          &output_description,
          D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
          nullptr,
          IID_PPV_ARGS(&output)))
      || FAILED(device->CreateCommittedResource(
          &readback_heap,
          D3D12_HEAP_FLAG_NONE,
          &readback_description,
          D3D12_RESOURCE_STATE_COPY_DEST,
          nullptr,
          IID_PPV_ARGS(&readback)))) {
    std::cerr << "failed to create result buffers\n";
    return 3;
  }

  const D3D12_DESCRIPTOR_HEAP_DESC descriptor_heap_description = {
      .Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
      .NumDescriptors = 1u,
      .Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE,
  };
  ComPtr<ID3D12DescriptorHeap> descriptor_heap;
  if (FAILED(device->CreateDescriptorHeap(
          &descriptor_heap_description,
          IID_PPV_ARGS(&descriptor_heap)))) {
    return 3;
  }
  const D3D12_UNORDERED_ACCESS_VIEW_DESC uav_description = {
      .Format = DXGI_FORMAT_UNKNOWN,
      .ViewDimension = D3D12_UAV_DIMENSION_BUFFER,
      .Buffer = {
          .FirstElement = 0u,
          .NumElements = static_cast<UINT>(result_count),
          .StructureByteStride = sizeof(std::uint32_t),
      },
  };
  device->CreateUnorderedAccessView(
      output.Get(),
      nullptr,
      &uav_description,
      descriptor_heap->GetCPUDescriptorHandleForHeapStart());

  ID3D12DescriptorHeap* descriptor_heaps[] = {descriptor_heap.Get()};
  command_list->SetDescriptorHeaps(1u, descriptor_heaps);
  command_list->SetComputeRootSignature(root_signature.Get());
  command_list->SetComputeRootDescriptorTable(
      0u,
      descriptor_heap->GetGPUDescriptorHandleForHeapStart());
  command_list->Dispatch(6u, 1u, 1u);

  const D3D12_RESOURCE_BARRIER output_barrier = {
      .Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
      .Transition = {
          .pResource = output.Get(),
          .Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
          .StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
          .StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE,
      },
  };
  command_list->ResourceBarrier(1u, &output_barrier);
  command_list->CopyBufferRegion(
      readback.Get(),
      0u,
      output.Get(),
      0u,
      result_size);
  if (FAILED(command_list->Close())) return 3;
  ID3D12CommandList* command_lists[] = {command_list.Get()};
  queue->ExecuteCommandLists(1u, command_lists);

  ComPtr<ID3D12Fence> fence;
  if (FAILED(device->CreateFence(
          0u,
          D3D12_FENCE_FLAG_NONE,
          IID_PPV_ARGS(&fence)))) {
    return 3;
  }
  HANDLE fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  if (fence_event == nullptr
      || !WaitForGpu(queue.Get(), fence.Get(), fence_event)) {
    if (fence_event != nullptr) CloseHandle(fence_event);
    return 3;
  }
  CloseHandle(fence_event);

  void* mapped = nullptr;
  const D3D12_RANGE read_range = {0u, result_size};
  if (FAILED(readback->Map(0u, &read_range, &mapped))) return 3;
  std::uint32_t failures = 0u;
  std::size_t hue_samples_outside_bt709 = 0u;
  const auto* failure_words = static_cast<const std::uint32_t*>(mapped);
  for (std::size_t index = 0u; index < result_count; ++index) {
    if ((failure_words[index] & (1u << 31u)) != 0u) {
      ++hue_samples_outside_bt709;
    }
    failures |= failure_words[index] & ~(1u << 31u);
  }
  if (hue_samples_outside_bt709 < 4u) failures |= 1u << 21u;
  const D3D12_RANGE empty_range = {};
  readback->Unmap(0u, &empty_range);

  if (failures == 0u) {
    std::cout << "Dying Light 2 selectable color-volume math: PASS\n";
    return 0;
  }

  constexpr std::array<const char*, 31u> failure_names = {
      "Off is not exact identity",
      "SDR is not exact identity",
      "Vanilla is not exact identity",
      "invalid injection is not exact identity",
      "Highlights changed an SDR-range color",
      "Full Scene did not expand an SDR-range saturated color",
      "near-black guard changed numerical shadow color",
      "NaN/Inf input produced non-finite output",
      "bright-color output was non-finite or non-deterministic",
      "CIE Y was not preserved",
      "MacLeod-Boynton hue direction changed",
      "output escaped Display-P3",
      "no bright saturated sample escaped BT.709",
      "D65 neutral drifted",
      "Full Scene was not fully active by 1 nit",
      "Highlights was not fully active at its derived endpoint",
      "zero strength is not exact identity",
      "hue-sweep output was non-finite",
      "MacLeod-Boynton hue-angle error exceeded 0.1 degrees",
      "hue-sweep CIE Y error exceeded 0.1 percent",
      "hue-sweep output escaped Display-P3",
      "bright hue sweep never escaped BT.709",
      "Full Scene changed content below 0.1 nit CIE Y",
      "Highlights changed content below Game Nits CIE Y",
      "BT.709 to BT.2020 round-trip exceeded the FP32 tolerance",
      "BT.709 to BT.2020 conversion did not preserve CIE Y",
      "D65 neutral drifted during BT.709 to BT.2020 conversion",
      "physical BT.2020 bound produced invalid or out-of-range output",
      "Display-P3 and BT.2020 targets produced identical output",
      "BT.2020 target did not preserve CIE Y or hue direction",
      "BT.2020 target escaped physical BT.2020",
  };
  std::cerr << "Dying Light 2 selectable color-volume failures: 0x"
            << std::hex << failures << std::dec << '\n';
  for (std::size_t bit = 0u; bit < failure_names.size(); ++bit) {
    if ((failures & (1u << bit)) != 0u) {
      std::cerr << "  - " << failure_names[bit] << '\n';
    }
  }
  return 1;
}
