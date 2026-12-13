#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <windows.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

struct alignas(16) Sample {
  float r;
  float g;
  float b;
  float a;
};

static_assert(sizeof(Sample) == 16u);

std::vector<std::uint8_t> ReadShader(const std::string& path) {
  std::ifstream stream(path, std::ios::binary | std::ios::ate);
  if (!stream) return {};
  const auto size = stream.tellg();
  if (size <= 0) return {};
  std::vector<std::uint8_t> result(static_cast<std::size_t>(size));
  stream.seekg(0, std::ios::beg);
  stream.read(
      reinterpret_cast<char*>(result.data()),
      static_cast<std::streamsize>(size));
  return stream.good() ? result : std::vector<std::uint8_t>{};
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

float EncodePq(float nits) {
  constexpr float m1 = 2610.f / 16384.f;
  constexpr float m2 = 2523.f / 32.f;
  constexpr float c1 = 3424.f / 4096.f;
  constexpr float c2 = 2413.f / 128.f;
  constexpr float c3 = 2392.f / 128.f;
  const float value = std::pow(std::max(nits, 0.f) / 10000.f, m1);
  return std::pow((c1 + c2 * value) / (1.f + c3 * value), m2);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: dyinglight2_output_encode_math_d3d12 <shader.cso>\n";
    return 2;
  }
  const auto code = ReadShader(argv[1]);
  if (code.empty()) return 2;

  ComPtr<IDXGIFactory4> factory;
  ComPtr<IDXGIAdapter> adapter;
  ComPtr<ID3D12Device> device;
  if (FAILED(CreateDXGIFactory2(0u, IID_PPV_ARGS(&factory)))
      || FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)))
      || FAILED(D3D12CreateDevice(
          adapter.Get(),
          D3D_FEATURE_LEVEL_11_0,
          IID_PPV_ARGS(&device)))) {
    return 3;
  }

  const D3D12_DESCRIPTOR_RANGE range = {
      .RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV,
      .NumDescriptors = 1u,
      .BaseShaderRegister = 0u,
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
    return 3;
  }

  constexpr UINT64 result_size = sizeof(Sample) * 8u;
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
    return 3;
  }

  const D3D12_DESCRIPTOR_HEAP_DESC heap_description = {
      .Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
      .NumDescriptors = 1u,
      .Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE,
  };
  ComPtr<ID3D12DescriptorHeap> heap;
  if (FAILED(device->CreateDescriptorHeap(
          &heap_description,
          IID_PPV_ARGS(&heap)))) {
    return 3;
  }
  const D3D12_UNORDERED_ACCESS_VIEW_DESC uav_description = {
      .Format = DXGI_FORMAT_UNKNOWN,
      .ViewDimension = D3D12_UAV_DIMENSION_BUFFER,
      .Buffer = {
          .NumElements = 6u,
          .StructureByteStride = sizeof(Sample),
      },
  };
  device->CreateUnorderedAccessView(
      output.Get(),
      nullptr,
      &uav_description,
      heap->GetCPUDescriptorHandleForHeapStart());

  ID3D12DescriptorHeap* heaps[] = {heap.Get()};
  command_list->SetDescriptorHeaps(1u, heaps);
  command_list->SetComputeRootSignature(root_signature.Get());
  command_list->SetComputeRootDescriptorTable(
      0u,
      heap->GetGPUDescriptorHandleForHeapStart());
  command_list->Dispatch(1u, 1u, 1u);
  const D3D12_RESOURCE_BARRIER barrier = {
      .Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION,
      .Transition = {
          .pResource = output.Get(),
          .Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
          .StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
          .StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE,
      },
  };
  command_list->ResourceBarrier(1u, &barrier);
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
          IID_PPV_ARGS(&fence)))
      || FAILED(queue->Signal(fence.Get(), 1u))) {
    return 3;
  }
  HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  if (event == nullptr
      || (fence->GetCompletedValue() < 1u
          && (FAILED(fence->SetEventOnCompletion(1u, event))
              || WaitForSingleObject(event, 30000u) != WAIT_OBJECT_0))) {
    if (event != nullptr) CloseHandle(event);
    return 3;
  }
  CloseHandle(event);

  void* mapped = nullptr;
  const D3D12_RANGE read_range = {0u, result_size};
  if (FAILED(readback->Map(0u, &read_range, &mapped))) return 3;
  std::array<Sample, 8u> samples = {};
  std::memcpy(samples.data(), mapped, result_size);
  readback->Unmap(0u, nullptr);

  constexpr std::array<float, 3u> sample_nits = {100.f, 203.f, 1000.f};
  for (std::size_t index = 0u; index < sample_nits.size(); ++index) {
    const auto& sample = samples[index];
    const auto expected_code = std::lround(EncodePq(sample_nits[index]) * 1023.f);
    for (const float channel : {sample.r, sample.g, sample.b}) {
      const auto actual_code = std::lround(channel * 1023.f);
      if (!std::isfinite(channel)
          || std::abs(actual_code - expected_code) > 1) {
        std::cerr << sample_nits[index] << " nit encode mismatch: expected "
                  << expected_code << ", got " << actual_code << '\n';
        return 1;
      }
    }
    if (std::abs(sample.a - 1.f) > 1e-6f) return 1;
  }
  const auto code_difference = std::max({
      std::abs(std::lround(samples[3].r * 1023.f)
               - std::lround(samples[4].r * 1023.f)),
      std::abs(std::lround(samples[3].g * 1023.f)
               - std::lround(samples[4].g * 1023.f)),
      std::abs(std::lround(samples[3].b * 1023.f)
               - std::lround(samples[4].b * 1023.f)),
  });
  if (code_difference <= 1
      || !(samples[3].r > samples[3].g && samples[3].r > samples[3].b)) {
    std::cerr << "signed Display-P3 carrier was folded by the final bridge\n";
    return 1;
  }
  const auto nonunity_expected = std::lround(EncodePq(50.75f) * 1023.f);
  for (const float channel : {samples[5].r, samples[5].g, samples[5].b}) {
    if (!std::isfinite(channel)
        || std::abs(std::lround(channel * 1023.f) - nonunity_expected) > 1) {
      std::cerr << "final exponent was applied before carrier decoding\n";
      return 1;
    }
  }
  for (std::size_t channel = 0u; channel < 3u; ++channel) {
    const auto* native = &samples[6].r;
    const auto* carrier = &samples[7].r;
    if (!std::isfinite(native[channel]) || !std::isfinite(carrier[channel])
        || std::abs(std::lround(native[channel] * 1023.f)
                    - std::lround(carrier[channel] * 1023.f))
               > 1) {
      std::cerr << "native sRGB and encoded float input domains diverged\n";
      return 1;
    }
  }

  std::cout << "Dying Light 2 HDR10 forward encode: PASS\n";
  return 0;
}
