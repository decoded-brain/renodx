#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <cstring>
#include <vector>

#include "common.hpp"

using Microsoft::WRL::ComPtr;
namespace transfer = renodx::test::resource_upgrade_transfer;

namespace {

bool HasDebugErrors(ID3D12InfoQueue* queue, std::string& detail) {
  if (queue == nullptr) return false;
  const UINT64 count = queue->GetNumStoredMessagesAllowedByRetrievalFilter();
  for (UINT64 i = 0; i < count; ++i) {
    SIZE_T size = 0;
    queue->GetMessage(i, nullptr, &size);
    std::vector<uint8_t> storage(size);
    auto* message = reinterpret_cast<D3D12_MESSAGE*>(storage.data());
    if (FAILED(queue->GetMessage(i, message, &size))) continue;
    if (message->Severity != D3D12_MESSAGE_SEVERITY_ERROR
        && message->Severity != D3D12_MESSAGE_SEVERITY_CORRUPTION) {
      continue;
    }
    detail = message->pDescription == nullptr ? "D3D12 debug-layer error" : message->pDescription;
    return true;
  }
  return false;
}

}  // namespace

int main() {
  const auto format = transfer::GetFormat();
  const bool use_mixed_clone_copy = transfer::UseMixedCloneCopy();
  const bool use_mixed_clone_resolve = transfer::UseMixedCloneResolve();
  const DXGI_FORMAT dxgi_format = format == transfer::Format::RGBA8
                                      ? DXGI_FORMAT_R8G8B8A8_UNORM
                                      : DXGI_FORMAT_R10G10B10A2_UNORM;

  ComPtr<ID3D12Debug> debug;
  if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) {
    debug->EnableDebugLayer();
  }

  ComPtr<IDXGIFactory4> factory;
  if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)))) {
    return transfer::Finish(false, "CreateDXGIFactory2 failed");
  }

  ComPtr<ID3D12Device> device;
  if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) {
    return transfer::Finish(false, "D3D12CreateDevice failed");
  }
  ComPtr<ID3D12InfoQueue> info_queue;
  device.As(&info_queue);
  if (info_queue) info_queue->ClearStoredMessages();

  D3D12_COMMAND_QUEUE_DESC queue_desc = {};
  queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
  ComPtr<ID3D12CommandQueue> queue;
  if (FAILED(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue)))) {
    return transfer::Finish(false, "CreateCommandQueue failed");
  }

  const D3D12_HEAP_PROPERTIES default_heap = {.Type = D3D12_HEAP_TYPE_DEFAULT};
  const D3D12_HEAP_PROPERTIES upload_heap = {.Type = D3D12_HEAP_TYPE_UPLOAD};
  const D3D12_HEAP_PROPERTIES readback_heap = {.Type = D3D12_HEAP_TYPE_READBACK};
  const D3D12_RESOURCE_DESC buffer_desc = {
      .Dimension = D3D12_RESOURCE_DIMENSION_BUFFER,
      .Width = 4096,
      .Height = 1,
      .DepthOrArraySize = 1,
      .MipLevels = 1,
      .Format = DXGI_FORMAT_UNKNOWN,
      .SampleDesc = {.Count = 1},
      .Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR,
  };
  D3D12_RESOURCE_DESC texture_desc = {
      .Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D,
      .Width = transfer::WIDTH,
      .Height = transfer::HEIGHT,
      .DepthOrArraySize = 1,
      .MipLevels = 1,
      .Format = dxgi_format,
      .SampleDesc = {.Count = use_mixed_clone_resolve ? 2u : 1u},
      .Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN,
      .Flags = use_mixed_clone_resolve
                   ? D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET
               : use_mixed_clone_copy
                   ? D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET
                   : D3D12_RESOURCE_FLAG_NONE,
  };

  ComPtr<ID3D12Resource> upload;
  ComPtr<ID3D12Resource> readback;
  ComPtr<ID3D12Resource> texture;
  ComPtr<ID3D12Resource> copy_dest;
  ComPtr<ID3D12Resource> resolve_dest;
  ComPtr<ID3D12DescriptorHeap> mixed_rtv_heap;
  ComPtr<ID3D12DescriptorHeap> mixed_srv_heap;
  HRESULT resource_result = device->CreateCommittedResource(
      &upload_heap,
      D3D12_HEAP_FLAG_NONE,
      &buffer_desc,
      D3D12_RESOURCE_STATE_GENERIC_READ,
      nullptr,
      IID_PPV_ARGS(&upload));
  if (SUCCEEDED(resource_result)) {
    resource_result = device->CreateCommittedResource(
        &readback_heap,
        D3D12_HEAP_FLAG_NONE,
        &buffer_desc,
        D3D12_RESOURCE_STATE_COPY_DEST,
        nullptr,
        IID_PPV_ARGS(&readback));
  }
  if (SUCCEEDED(resource_result)) {
    resource_result = device->CreateCommittedResource(
        &default_heap,
        D3D12_HEAP_FLAG_NONE,
        &texture_desc,
        use_mixed_clone_resolve
            ? D3D12_RESOURCE_STATE_RENDER_TARGET
            : D3D12_RESOURCE_STATE_COPY_DEST,
        nullptr,
        IID_PPV_ARGS(&texture));
  }
  if (FAILED(resource_result)) {
    std::string detail;
    if (HasDebugErrors(info_queue.Get(), detail)) {
      return transfer::Finish(false, detail);
    }
    return transfer::Finish(
        false,
        "CreateCommittedResource failed with HRESULT "
            + std::to_string(static_cast<uint32_t>(resource_result)));
  }
  if (use_mixed_clone_copy) {
    auto copy_dest_desc = texture_desc;
    copy_dest_desc.Flags = D3D12_RESOURCE_FLAG_NONE;
    if (FAILED(device->CreateCommittedResource(
            &default_heap,
            D3D12_HEAP_FLAG_NONE,
            &copy_dest_desc,
            D3D12_RESOURCE_STATE_COPY_DEST,
            nullptr,
            IID_PPV_ARGS(&copy_dest)))) {
      return transfer::Finish(false, "mixed-copy destination creation failed");
    }

    const D3D12_DESCRIPTOR_HEAP_DESC rtv_heap_desc = {
        .Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV,
        .NumDescriptors = 1,
    };
    if (FAILED(device->CreateDescriptorHeap(&rtv_heap_desc, IID_PPV_ARGS(&mixed_rtv_heap)))) {
      return transfer::Finish(false, "mixed-copy RTV heap creation failed");
    }
    device->CreateRenderTargetView(texture.Get(), nullptr, mixed_rtv_heap->GetCPUDescriptorHandleForHeapStart());
  }
  if (use_mixed_clone_resolve) {
    auto resolve_dest_desc = texture_desc;
    resolve_dest_desc.SampleDesc.Count = 1;
    resolve_dest_desc.Flags = D3D12_RESOURCE_FLAG_NONE;
    if (FAILED(device->CreateCommittedResource(
            &default_heap,
            D3D12_HEAP_FLAG_NONE,
            &resolve_dest_desc,
            D3D12_RESOURCE_STATE_RESOLVE_DEST,
            nullptr,
            IID_PPV_ARGS(&resolve_dest)))) {
      return transfer::Finish(false, "mixed-resolve destination creation failed");
    }

    const D3D12_DESCRIPTOR_HEAP_DESC rtv_heap_desc = {
        .Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV,
        .NumDescriptors = 1,
    };
    const D3D12_DESCRIPTOR_HEAP_DESC srv_heap_desc = {
        .Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
        .NumDescriptors = 1,
    };
    if (FAILED(device->CreateDescriptorHeap(&rtv_heap_desc, IID_PPV_ARGS(&mixed_rtv_heap)))
        || FAILED(device->CreateDescriptorHeap(&srv_heap_desc, IID_PPV_ARGS(&mixed_srv_heap)))) {
      return transfer::Finish(false, "mixed-resolve descriptor heap creation failed");
    }
    device->CreateRenderTargetView(texture.Get(), nullptr, mixed_rtv_heap->GetCPUDescriptorHandleForHeapStart());
    device->CreateShaderResourceView(resolve_dest.Get(), nullptr, mixed_srv_heap->GetCPUDescriptorHandleForHeapStart());
  }

  uint8_t* upload_data = nullptr;
  if (FAILED(upload->Map(0, nullptr, reinterpret_cast<void**>(&upload_data)))) {
    return transfer::Finish(false, "upload Map failed");
  }
  std::memset(upload_data, transfer::SENTINEL, 4096);
  for (uint32_t y = 0; y < transfer::HEIGHT; ++y) {
    for (uint32_t x = 0; x < transfer::WIDTH; ++x) {
      const uint32_t packed = transfer::Packed(x, y, format);
      std::memcpy(upload_data + transfer::UPLOAD_OFFSET + y * 256u + x * sizeof(packed), &packed, sizeof(packed));
    }
  }
  upload->Unmap(0, nullptr);

  uint8_t* initial_readback_data = nullptr;
  const D3D12_RANGE no_read = {};
  if (FAILED(readback->Map(0, &no_read, reinterpret_cast<void**>(&initial_readback_data)))) {
    return transfer::Finish(false, "readback initialization Map failed");
  }
  std::memset(initial_readback_data, transfer::SENTINEL, 4096);
  const D3D12_RANGE all_written = {.Begin = 0, .End = 4096};
  readback->Unmap(0, &all_written);

  ComPtr<ID3D12CommandAllocator> allocator;
  ComPtr<ID3D12GraphicsCommandList> command_list;
  if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)))
      || FAILED(device->CreateCommandList(
          0,
          D3D12_COMMAND_LIST_TYPE_DIRECT,
          allocator.Get(),
          nullptr,
          IID_PPV_ARGS(&command_list)))) {
    return transfer::Finish(false, "command-list creation failed");
  }

  D3D12_TEXTURE_COPY_LOCATION upload_location = {};
  upload_location.pResource = upload.Get();
  upload_location.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
  upload_location.PlacedFootprint = {
      .Offset = transfer::UPLOAD_OFFSET,
      .Footprint = {
          .Format = dxgi_format,
          .Width = transfer::WIDTH,
          .Height = transfer::HEIGHT,
          .Depth = 1,
          .RowPitch = 256,
      },
  };
  D3D12_TEXTURE_COPY_LOCATION texture_location = {};
  texture_location.pResource = texture.Get();
  texture_location.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
  D3D12_RESOURCE_BARRIER barrier = {};
  barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
  barrier.Transition.pResource = texture.Get();
  barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;

  if (use_mixed_clone_resolve) {
    const auto clear_color = transfer::Expected(0u, 0u, format);
    command_list->ClearRenderTargetView(
        mixed_rtv_heap->GetCPUDescriptorHandleForHeapStart(),
        clear_color.data(),
        0u,
        nullptr);
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RESOLVE_SOURCE;
    command_list->ResourceBarrier(1, &barrier);
    command_list->ResolveSubresource(resolve_dest.Get(), 0u, texture.Get(), 0u, dxgi_format);
    barrier.Transition.pResource = resolve_dest.Get();
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RESOLVE_DEST;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    command_list->ResourceBarrier(1, &barrier);
    texture_location.pResource = resolve_dest.Get();
  } else {
    command_list->CopyTextureRegion(&texture_location, 0, 0, 0, &upload_location, nullptr);
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    command_list->ResourceBarrier(1, &barrier);
  }

  if (use_mixed_clone_copy) {
    command_list->CopyResource(copy_dest.Get(), texture.Get());
    barrier.Transition.pResource = copy_dest.Get();
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    command_list->ResourceBarrier(1, &barrier);
    texture_location.pResource = copy_dest.Get();
  }

  D3D12_TEXTURE_COPY_LOCATION readback_location = upload_location;
  readback_location.pResource = readback.Get();
  readback_location.PlacedFootprint.Offset = transfer::READBACK_OFFSET;
  command_list->CopyTextureRegion(&readback_location, 0, 0, 0, &texture_location, nullptr);

  const HRESULT close_result = command_list->Close();
  if (FAILED(close_result)) {
    std::string detail;
    if (!HasDebugErrors(info_queue.Get(), detail)) {
      detail = "Close command list failed with HRESULT " + std::to_string(static_cast<uint32_t>(close_result));
    }
    return transfer::Finish(false, detail);
  }
  ID3D12CommandList* lists[] = {command_list.Get()};
  queue->ExecuteCommandLists(1, lists);

  ComPtr<ID3D12Fence> fence;
  if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) {
    return transfer::Finish(false, "CreateFence failed");
  }
  HANDLE event_handle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
  if (event_handle == nullptr
      || FAILED(queue->Signal(fence.Get(), 1))
      || (fence->GetCompletedValue() < 1
          && (FAILED(fence->SetEventOnCompletion(1, event_handle))
              || WaitForSingleObject(event_handle, 10000) != WAIT_OBJECT_0))) {
    if (event_handle != nullptr) CloseHandle(event_handle);
    return transfer::Finish(false, "GPU synchronization failed");
  }
  CloseHandle(event_handle);

  std::string detail;
  if (HasDebugErrors(info_queue.Get(), detail)) {
    return transfer::Finish(false, detail);
  }

  uint8_t* readback_data = nullptr;
  const D3D12_RANGE read_range = {
      .Begin = transfer::READBACK_OFFSET,
      .End = transfer::READBACK_OFFSET + 4u * 256u,
  };
  if (FAILED(readback->Map(0, &read_range, reinterpret_cast<void**>(&readback_data)))) {
    return transfer::Finish(false, "readback Map failed");
  }

  bool matches = true;
  for (uint32_t y = 0; y < transfer::HEIGHT && matches; ++y) {
    for (uint32_t x = 0; x < transfer::WIDTH; ++x) {
      uint32_t actual = 0;
      std::memcpy(&actual, readback_data + transfer::READBACK_OFFSET + y * 256u + x * sizeof(actual), sizeof(actual));
      const auto expected = transfer::Packed(
          use_mixed_clone_resolve ? 0u : x,
          use_mixed_clone_resolve ? 0u : y,
          format);
      if (actual != expected) {
        matches = false;
        break;
      }
    }
  }
  readback->Unmap(0, nullptr);
  return transfer::Finish(
      matches,
      matches
          ? (use_mixed_clone_resolve
                 ? "native D3D12 resolve fallback preserved data across a mixed original/clone route"
             : use_mixed_clone_copy
                 ? "native D3D12 CopyResource fallback preserved data across a mixed clone/original route"
                 : "native D3D12 upload/readback preserved application-visible data")
          : "application readback did not contain the uploaded packed pixels");
}
