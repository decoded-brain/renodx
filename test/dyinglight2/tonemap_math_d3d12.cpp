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
#include <limits>
#include <span>
#include <string>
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

struct alignas(16) PsychoVControls {
  float cone_response;
  float exposure_match;
  float vanilla_slope;
  float raw_output;
};

static_assert(sizeof(PsychoVControls) == 16u);

struct ControlCase {
  const char* name;
  PsychoVControls controls;
  std::size_t anchor_index;
};

constexpr std::size_t kSampleCount = 64u;
constexpr std::size_t kNeutralBegin = 3u;
constexpr std::size_t kNeutralEnd = 22u;
constexpr std::size_t kCapturedAnchorIndex = 11u;
constexpr std::size_t kSceneAnchorIndex = 12u;
constexpr std::size_t kMaterialBegin = 4u;
constexpr std::size_t kMaterialEnd = 39u;
constexpr std::size_t kNonNeutralBegin = 25u;
constexpr std::size_t kNonNeutralEnd = kSampleCount - 1u;
constexpr float kPeakRelative100 = 10.f;
constexpr float kCapturedAnchorInput = 0.17800304f;
constexpr float kMaterialDifference = 1.0e-3f;
constexpr std::array<ControlCase, 5u> kControlCases = {{
    {
        "baseline",
        {1.f, 1.f, 1.f, 0.f},
        kCapturedAnchorIndex,
    },
    {
        "lower cone response",
        {0.5f, 1.f, 1.f, 0.f},
        kCapturedAnchorIndex,
    },
    {
        "exposure match off",
        {1.f, 0.f, 1.f, 0.f},
        kSceneAnchorIndex,
    },
    {
        "vanilla HDR slope off",
        {1.f, 1.f, 0.f, 0.f},
        kCapturedAnchorIndex,
    },
    {
        "raw mapper output",
        {1.f, 1.f, 1.f, 1.f},
        kCapturedAnchorIndex,
    },
}};
constexpr std::size_t kRawControlIndex = kControlCases.size() - 1u;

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

std::array<Sample, kSampleCount> BuildSamples() {
  std::array<Sample, kSampleCount> samples = {};
  const std::array<float, 25u> neutral = {
      -4.f,
      -1.f,
      -0.1f,
      0.f,
      1.0e-6f,
      1.0e-4f,
      0.001f,
      0.01f,
      0.02f,
      0.05f,
      0.1f,
      kCapturedAnchorInput,
      0.18f,
      0.25f,
      0.5f,
      1.f,
      2.f,
      4.f,
      8.f,
      16.f,
      64.f,
      65504.f,
      std::numeric_limits<float>::infinity(),
      -std::numeric_limits<float>::infinity(),
      std::numeric_limits<float>::quiet_NaN(),
  };
  for (std::size_t index = 0u; index < neutral.size(); ++index) {
    samples[index] = {neutral[index], neutral[index], neutral[index], 1.f};
  }

  const std::array<Sample, 18u> colors = {{
      {1.f, 0.f, 0.f, 1.f},
      {0.f, 1.f, 0.f, 1.f},
      {0.f, 0.f, 1.f, 1.f},
      {1.f, 1.f, 0.f, 1.f},
      {1.f, 0.f, 1.f, 1.f},
      {0.f, 1.f, 1.f, 1.f},
      {1.f, 1.f, 1.f, 1.f},
      {1.6605f, -0.1246f, -0.0182f, 1.f},
      {-0.5876f, 1.1329f, -0.1006f, 1.f},
      {-0.0728f, -0.0083f, 1.1187f, 1.f},
      {4.f, -1.f, 0.25f, 1.f},
      {-2.f, 3.f, 0.5f, 1.f},
      {32.f, 1.f, 0.f, 1.f},
      {0.f, 32.f, 1.f, 1.f},
      {1.f, 0.f, 32.f, 1.f},
      {65504.f, 0.f, 0.f, 1.f},
      {0.f, 65504.f, 0.f, 1.f},
      {0.f, 0.f, 65504.f, 1.f},
  }};
  std::copy(colors.begin(), colors.end(), samples.begin() + neutral.size());
  for (std::size_t index = neutral.size() + colors.size();
       index < samples.size();
       ++index) {
    const float x = static_cast<float>(index - neutral.size()) * 0.173f;
    samples[index] = {
        std::sin(x) * 8.f,
        std::cos(x * 1.7f) * 4.f,
        std::sin(x * 2.3f + 0.5f) * 16.f,
        1.f,
    };
  }
  return samples;
}

float Luminance(const Sample& sample) {
  return 0.2627f * sample.r + 0.6780f * sample.g + 0.0593f * sample.b;
}

bool ValidateDominantChannel(
    const std::string& mode,
    std::span<const Sample> values,
    std::size_t index,
    std::size_t expected_channel) {
  const std::array<float, 3u> channels = {
      values[index].r,
      values[index].g,
      values[index].b,
  };
  const float other_max = std::max(
      channels[(expected_channel + 1u) % 3u],
      channels[(expected_channel + 2u) % 3u]);
  if (channels[expected_channel] + 2.0e-4f < other_max) {
    std::cerr << mode << ": primary hue ordering changed at sample " << index
              << " = (" << channels[0] << ", " << channels[1] << ", "
              << channels[2] << ")\n";
    return false;
  }
  return true;
}

bool Validate(
    const std::string& mode,
    std::span<const Sample> first,
    std::span<const Sample> second,
    std::size_t anchor_index,
    bool validate_primary_hue = true) {
  for (std::size_t index = 0u; index < first.size(); ++index) {
    const auto& value = first[index];
    if (!std::isfinite(value.r) || !std::isfinite(value.g)
        || !std::isfinite(value.b) || !std::isfinite(value.a)) {
      std::cerr << mode << ": non-finite output at sample " << index << '\n';
      return false;
    }
    if (std::min({value.r, value.g, value.b}) < -1.0e-4f
        || std::max({value.r, value.g, value.b})
               > kPeakRelative100 * 1.01f) {
      std::cerr << mode << ": peak/range violation at sample " << index
                << " = (" << value.r << ", " << value.g << ", "
                << value.b << ")\n";
      return false;
    }
    if (std::abs(value.a - 1.f) > 1.0e-6f) {
      std::cerr << mode << ": alpha contract failed at sample " << index << '\n';
      return false;
    }
    if (std::memcmp(&value, &second[index], sizeof(Sample)) != 0) {
      std::cerr << mode << ": non-deterministic output at sample " << index
                << '\n';
      return false;
    }
  }

  float previous_luminance = -1.f;
  for (std::size_t index = kNeutralBegin; index <= kNeutralEnd; ++index) {
    const auto& value = first[index];
    const float luminance = Luminance(value);
    if (luminance + 2.0e-4f < previous_luminance) {
      std::cerr << mode << ": neutral ramp is not monotonic at sample "
                << index << '\n';
      return false;
    }
    previous_luminance = luminance;
    const float tolerance = std::max(2.0e-3f, luminance * 2.0e-3f);
    if (std::abs(value.r - value.g) > tolerance
        || std::abs(value.g - value.b) > tolerance) {
      std::cerr << mode << ": D65 neutral drift at sample " << index << '\n';
      return false;
    }
  }

  const float anchor = Luminance(first[anchor_index]);
  const float expected_anchor = 0.18f * 203.f / 100.f;
  if (std::abs(anchor - expected_anchor) > 0.025f) {
    std::cerr << mode << ": 18% anchor drifted: " << anchor
              << " expected " << expected_anchor << '\n';
    return false;
  }

  if (!validate_primary_hue) return true;
  return ValidateDominantChannel(mode, first, 25u, 0u)
         && ValidateDominantChannel(mode, first, 26u, 1u)
         && ValidateDominantChannel(mode, first, 27u, 2u)
         && ValidateDominantChannel(mode, first, 37u, 0u)
         && ValidateDominantChannel(mode, first, 38u, 1u)
         && ValidateDominantChannel(mode, first, 39u, 2u);
}

bool ValidateMaterialDifference(
    const std::string& mode,
    const std::string& control,
    std::span<const Sample> baseline,
    std::span<const Sample> changed) {
  float maximum_difference = 0.f;
  std::size_t maximum_index = 0u;
  for (std::size_t index = kMaterialBegin; index <= kMaterialEnd; ++index) {
    const float difference = std::max({
        std::abs(baseline[index].r - changed[index].r),
        std::abs(baseline[index].g - changed[index].g),
        std::abs(baseline[index].b - changed[index].b),
    });
    if (difference > maximum_difference) {
      maximum_difference = difference;
      maximum_index = index;
    }
  }
  if (maximum_difference < kMaterialDifference) {
    std::cerr << mode << '/' << control
              << ": control did not materially affect output; maximum RGB "
                 "difference was "
              << maximum_difference << '\n';
    return false;
  }
  std::cout << mode << '/' << control << ": maximum RGB difference "
            << maximum_difference << " at sample " << maximum_index << '\n';
  return true;
}

bool ValidateRaw(
    const std::string& mode,
    std::span<const Sample> first,
    std::span<const Sample> second) {
  for (std::size_t index = 0u; index < first.size(); ++index) {
    const auto& value = first[index];
    if (!std::isfinite(value.r) || !std::isfinite(value.g)
        || !std::isfinite(value.b) || !std::isfinite(value.a)) {
      std::cerr << mode << ": non-finite raw mapper output at sample "
                << index << '\n';
      return false;
    }
    if (std::abs(value.a - 1.f) > 1.0e-6f
        || std::memcmp(&value, &second[index], sizeof(Sample)) != 0) {
      std::cerr << mode << ": raw mapper output is not deterministic at sample "
                << index << '\n';
      return false;
    }
  }
  return true;
}

bool ValidateMapperDifference(
    const std::string& first_mode,
    const std::string& second_mode,
    std::span<const Sample> first,
    std::span<const Sample> second) {
  float maximum_difference = 0.f;
  std::size_t materially_different_samples = 0u;
  for (std::size_t index = kNonNeutralBegin;
       index <= kNonNeutralEnd;
       ++index) {
    const float difference = std::max({
        std::abs(first[index].r - second[index].r),
        std::abs(first[index].g - second[index].g),
        std::abs(first[index].b - second[index].b),
    });
    maximum_difference = std::max(maximum_difference, difference);
    if (difference > 2.0e-4f) ++materially_different_samples;
  }
  constexpr std::size_t sample_count =
      kNonNeutralEnd - kNonNeutralBegin + 1u;
  constexpr std::size_t minimum_different_samples =
      (sample_count + 99u) / 100u;
  if (maximum_difference < 1.0e-3f
      || materially_different_samples < minimum_different_samples) {
    std::cerr << first_mode << '/' << second_mode
              << ": mapper outputs are not materially distinct; max="
              << maximum_difference << ", changed="
              << materially_different_samples << '/' << sample_count << '\n';
    return false;
  }
  std::cout << first_mode << '/' << second_mode
            << ": mapper distinction max=" << maximum_difference
            << ", changed=" << materially_different_samples << '/'
            << sample_count << '\n';
  return true;
}

D3D12_RESOURCE_DESC BufferDescription(
    std::size_t bytes,
    D3D12_RESOURCE_FLAGS flags) {
  return {
      .Dimension = D3D12_RESOURCE_DIMENSION_BUFFER,
      .Width = static_cast<UINT64>(bytes),
      .Height = 1u,
      .DepthOrArraySize = 1u,
      .MipLevels = 1u,
      .Format = DXGI_FORMAT_UNKNOWN,
      .SampleDesc = {.Count = 1u},
      .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR,
      .Flags = flags,
  };
}

bool WaitForGpu(
    ID3D12CommandQueue* queue,
    ID3D12Fence* fence,
    HANDLE event,
    UINT64* fence_value) {
  ++*fence_value;
  if (FAILED(queue->Signal(fence, *fence_value))) return false;
  if (fence->GetCompletedValue() >= *fence_value) return true;
  return SUCCEEDED(fence->SetEventOnCompletion(*fence_value, event))
         && WaitForSingleObject(event, 30000) == WAIT_OBJECT_0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 8) {
    std::cerr << "usage: dyinglight2_tonemap_math_d3d12 <Vanilla.cso>"
                 " <P17.cso> <P22.cso> <P24.cso> <P25.cso> <P30.cso>"
                 " <RenoDRT.cso>\n";
    return 2;
  }

  ComPtr<IDXGIFactory4> factory;
  ComPtr<IDXGIAdapter> warp_adapter;
  ComPtr<ID3D12Device> device;
  if (FAILED(CreateDXGIFactory2(0u, IID_PPV_ARGS(&factory)))
      || FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp_adapter)))
      || FAILED(D3D12CreateDevice(
          warp_adapter.Get(),
          D3D_FEATURE_LEVEL_11_0,
          IID_PPV_ARGS(&device)))) {
    std::cerr << "failed to create a D3D12 WARP device\n";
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
          nullptr,
          IID_PPV_ARGS(&command_list)))) {
    std::cerr << "failed to create D3D12 compute command objects\n";
    return 3;
  }
  if (FAILED(command_list->Close())) return 3;

  const std::array<D3D12_DESCRIPTOR_RANGE, 2u> ranges = {{
      {
          .RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV,
          .NumDescriptors = 1u,
          .BaseShaderRegister = 0u,
          .RegisterSpace = 0u,
          .OffsetInDescriptorsFromTableStart = 0u,
      },
      {
          .RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV,
          .NumDescriptors = 1u,
          .BaseShaderRegister = 0u,
          .RegisterSpace = 0u,
          .OffsetInDescriptorsFromTableStart = 0u,
      },
  }};
  std::array<D3D12_ROOT_PARAMETER, 3u> parameters = {};
  for (std::size_t index = 0u; index < ranges.size(); ++index) {
    parameters[index].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[index].DescriptorTable = {
        .NumDescriptorRanges = 1u,
        .pDescriptorRanges = &ranges[index],
    };
    parameters[index].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
  }
  parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
  parameters[2].Constants = {
      .ShaderRegister = 0u,
      .RegisterSpace = 0u,
      .Num32BitValues = sizeof(PsychoVControls) / sizeof(float),
  };
  parameters[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
  const D3D12_ROOT_SIGNATURE_DESC root_description = {
      .NumParameters = static_cast<UINT>(parameters.size()),
      .pParameters = parameters.data(),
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
    std::cerr << "failed to create D3D12 root signature\n";
    return 3;
  }

  constexpr std::size_t buffer_size = sizeof(Sample) * kSampleCount;
  const D3D12_HEAP_PROPERTIES upload_heap = {
      .Type = D3D12_HEAP_TYPE_UPLOAD,
  };
  const D3D12_HEAP_PROPERTIES default_heap = {
      .Type = D3D12_HEAP_TYPE_DEFAULT,
  };
  const D3D12_HEAP_PROPERTIES readback_heap = {
      .Type = D3D12_HEAP_TYPE_READBACK,
  };
  const auto input_description = BufferDescription(
      buffer_size,
      D3D12_RESOURCE_FLAG_NONE);
  const auto output_description = BufferDescription(
      buffer_size,
      D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
  ComPtr<ID3D12Resource> input;
  ComPtr<ID3D12Resource> output;
  ComPtr<ID3D12Resource> readback;
  if (FAILED(device->CreateCommittedResource(
          &upload_heap,
          D3D12_HEAP_FLAG_NONE,
          &input_description,
          D3D12_RESOURCE_STATE_GENERIC_READ,
          nullptr,
          IID_PPV_ARGS(&input)))
      || FAILED(device->CreateCommittedResource(
          &default_heap,
          D3D12_HEAP_FLAG_NONE,
          &output_description,
          D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
          nullptr,
          IID_PPV_ARGS(&output)))
      || FAILED(device->CreateCommittedResource(
          &readback_heap,
          D3D12_HEAP_FLAG_NONE,
          &input_description,
          D3D12_RESOURCE_STATE_COPY_DEST,
          nullptr,
          IID_PPV_ARGS(&readback)))) {
    std::cerr << "failed to create D3D12 sample buffers\n";
    return 3;
  }

  const auto samples = BuildSamples();
  void* input_mapped = nullptr;
  const D3D12_RANGE empty_range = {};
  if (FAILED(input->Map(0u, &empty_range, &input_mapped))) return 3;
  std::memcpy(input_mapped, samples.data(), buffer_size);
  input->Unmap(0u, nullptr);

  const D3D12_DESCRIPTOR_HEAP_DESC descriptor_heap_description = {
      .Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
      .NumDescriptors = 2u,
      .Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE,
  };
  ComPtr<ID3D12DescriptorHeap> descriptor_heap;
  if (FAILED(device->CreateDescriptorHeap(
          &descriptor_heap_description,
          IID_PPV_ARGS(&descriptor_heap)))) {
    return 3;
  }
  const UINT descriptor_size = device->GetDescriptorHandleIncrementSize(
      D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
  D3D12_CPU_DESCRIPTOR_HANDLE descriptor =
      descriptor_heap->GetCPUDescriptorHandleForHeapStart();
  const D3D12_SHADER_RESOURCE_VIEW_DESC srv_description = {
      .Format = DXGI_FORMAT_UNKNOWN,
      .ViewDimension = D3D12_SRV_DIMENSION_BUFFER,
      .Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING,
      .Buffer = {
          .FirstElement = 0u,
          .NumElements = static_cast<UINT>(kSampleCount),
          .StructureByteStride = sizeof(Sample),
      },
  };
  device->CreateShaderResourceView(input.Get(), &srv_description, descriptor);
  descriptor.ptr += descriptor_size;
  const D3D12_UNORDERED_ACCESS_VIEW_DESC uav_description = {
      .Format = DXGI_FORMAT_UNKNOWN,
      .ViewDimension = D3D12_UAV_DIMENSION_BUFFER,
      .Buffer = {
          .FirstElement = 0u,
          .NumElements = static_cast<UINT>(kSampleCount),
          .StructureByteStride = sizeof(Sample),
      },
  };
  device->CreateUnorderedAccessView(
      output.Get(),
      nullptr,
      &uav_description,
      descriptor);

  ComPtr<ID3D12Fence> fence;
  if (FAILED(device->CreateFence(
          0u,
          D3D12_FENCE_FLAG_NONE,
          IID_PPV_ARGS(&fence)))) {
    return 3;
  }
  HANDLE fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  if (fence_event == nullptr) return 3;
  UINT64 fence_value = 0u;

  const std::array<const char*, 7u> mode_names = {
      "Vanilla",
      "PsychoV-17",
      "PsychoV-22",
      "PsychoV-24",
      "PsychoV-25",
      "PsychoV-30",
      "RenoDRT",
  };
  bool passed = true;
  std::array<std::array<Sample, kSampleCount>, 7u> mapper_raw_outputs = {};
  for (std::size_t mode = 0u; mode < mode_names.size(); ++mode) {
    bool mode_passed = true;
    const auto code = ReadShader(argv[mode + 1u]);
    if (code.empty()) {
      std::cerr << mode_names[mode] << ": failed to read shader\n";
      passed = false;
      continue;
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
      std::cerr << mode_names[mode]
                << ": compute pipeline creation failed\n";
      passed = false;
      continue;
    }

    std::array<
        std::array<std::array<Sample, kSampleCount>, 2u>,
        kControlCases.size()>
        results = {};
    const std::size_t control_case_count = kControlCases.size();
    for (std::size_t control_case = 0u;
         control_case < control_case_count && mode_passed;
         ++control_case) {
      for (std::size_t run = 0u;
           run < results[control_case].size();
           ++run) {
        if (FAILED(allocator->Reset())
            || FAILED(command_list->Reset(allocator.Get(), pipeline.Get()))) {
          mode_passed = false;
          break;
        }
        ID3D12DescriptorHeap* descriptor_heaps[] = {descriptor_heap.Get()};
        command_list->SetDescriptorHeaps(1u, descriptor_heaps);
        command_list->SetComputeRootSignature(root_signature.Get());
        D3D12_GPU_DESCRIPTOR_HANDLE gpu_descriptor =
            descriptor_heap->GetGPUDescriptorHandleForHeapStart();
        command_list->SetComputeRootDescriptorTable(0u, gpu_descriptor);
        gpu_descriptor.ptr += descriptor_size;
        command_list->SetComputeRootDescriptorTable(1u, gpu_descriptor);
        command_list->SetComputeRoot32BitConstants(
            2u,
            static_cast<UINT>(sizeof(PsychoVControls) / sizeof(float)),
            &kControlCases[control_case].controls,
            0u);
        command_list->Dispatch(1u, 1u, 1u);

        const D3D12_RESOURCE_BARRIER uav_barrier = {
            .Type = D3D12_RESOURCE_BARRIER_TYPE_UAV,
            .UAV = {.pResource = output.Get()},
        };
        command_list->ResourceBarrier(1u, &uav_barrier);
        D3D12_RESOURCE_BARRIER output_barrier = {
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
            buffer_size);
        std::swap(
            output_barrier.Transition.StateBefore,
            output_barrier.Transition.StateAfter);
        command_list->ResourceBarrier(1u, &output_barrier);
        if (FAILED(command_list->Close())) {
          mode_passed = false;
          break;
        }
        ID3D12CommandList* command_lists[] = {command_list.Get()};
        queue->ExecuteCommandLists(1u, command_lists);
        if (!WaitForGpu(
                queue.Get(),
                fence.Get(),
                fence_event,
                &fence_value)) {
          mode_passed = false;
          break;
        }

        void* readback_mapped = nullptr;
        const D3D12_RANGE read_range = {0u, buffer_size};
        if (FAILED(readback->Map(0u, &read_range, &readback_mapped))) {
          mode_passed = false;
          break;
        }
        std::memcpy(
            results[control_case][run].data(),
            readback_mapped,
            buffer_size);
        readback->Unmap(0u, &empty_range);
      }
    }
    if (mode_passed) {
      bool validation_passed = true;
      for (std::size_t control_case = 0u;
           control_case < control_case_count;
           ++control_case) {
        validation_passed =
            (control_case == kRawControlIndex
                 ? ValidateRaw(
                       std::string(mode_names[mode]) + "/raw",
                       results[control_case][0],
                       results[control_case][1])
                 : Validate(
                       std::string(mode_names[mode]) + '/'
                           + kControlCases[control_case].name,
                       results[control_case][0],
                       results[control_case][1],
                       mode + 1u == mode_names.size()
                           ? kSceneAnchorIndex
                           : kControlCases[control_case].anchor_index,
                       mode != 0u))
            && validation_passed;
      }
      if (mode >= 1u && mode + 1u != mode_names.size()) {
        for (std::size_t control_case = 1u;
             control_case < kRawControlIndex;
             ++control_case) {
          validation_passed = ValidateMaterialDifference(
                                  mode_names[mode],
                                  kControlCases[control_case].name,
                                  results[0][0],
                                  results[control_case][0])
                              && validation_passed;
        }
      }
      mode_passed = validation_passed;
    }
    mapper_raw_outputs[mode] = results[kRawControlIndex][0];
    if (mode + 1u == mode_names.size()) {
      const bool preserved_signed_bt709 = std::any_of(
          mapper_raw_outputs[mode].begin(),
          mapper_raw_outputs[mode].end(),
          [](const Sample& sample) {
            return std::min({sample.r, sample.g, sample.b}) < -1.0e-5f;
          });
      if (!preserved_signed_bt709) {
        std::cerr << "RenoDRT: raw mapper output did not preserve any signed "
                     "BT.709 wide-gamut component\n";
        mode_passed = false;
      }
    }
    passed = passed && mode_passed;
    std::cout << mode_names[mode] << ": "
              << (mode_passed ? "PASS" : "FAIL") << '\n';
  }

  for (std::size_t first = 1u; first < mapper_raw_outputs.size(); ++first) {
    for (std::size_t second = first + 1u;
         second < mapper_raw_outputs.size();
         ++second) {
      passed = ValidateMapperDifference(
                   mode_names[first],
                   mode_names[second],
                   mapper_raw_outputs[first],
                   mapper_raw_outputs[second])
               && passed;
    }
  }

  WaitForGpu(queue.Get(), fence.Get(), fence_event, &fence_value);
  CloseHandle(fence_event);
  return passed ? 0 : 1;
}
