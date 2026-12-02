// Capture images on Direct3D 12 (Windows only), on Godot's own device.
//
// Two ways to read the frames back, chosen from the GPU architecture (the
// other one is the fallback):
//
// - Discrete GPU: the images live in video memory (default heap). Once the
//   frame that wrote an image has passed Godot's fence, the reader thread
//   copies it into a readback buffer with a copy queue of its own, waits for
//   that copy (on the reader thread), and reads the buffer from cached system
//   memory. Nothing is added to Godot's queue.
// - Integrated GPU (UMA, and WARP): textures in a custom heap in system
//   memory, written by the GPU and read with ReadFromSubresource. Cheap there
//   (0.2 ms per 720p frame on WARP, where the copy queue costs 16 ms), but very
//   slow on a discrete GPU (17 ms measured on an RTX 5060 Ti).
//
// In both cases the images are created for simultaneous access: Godot places
// no barrier on them, and they decay to the common state after each of its
// submissions, so that another queue (or the CPU) may read them.
//
// Direct3D 12 is reached through COM interfaces only: no import library, no
// DLL loaded by the extension (Godot already has the device).

#ifdef _WIN32

#include "capture_images.h"

#include <windows.h>

#include <d3d12.h>

#include <vector>

using namespace godot;

namespace playtrail {

namespace {

template <typename T>
void release(T *&r_object) {
	if (r_object != nullptr) {
		r_object->Release();
		r_object = nullptr;
	}
}

class D3d12CaptureImages : public CaptureImages {
public:
	~D3d12CaptureImages() override { destroy(); }

	bool init(RenderingDevice *p_rd, String &r_error) override {
		device = reinterpret_cast<ID3D12Device *>(p_rd->get_driver_resource(RenderingDevice::DRIVER_RESOURCE_LOGICAL_DEVICE, RID(), 0));
		godot_queue = reinterpret_cast<ID3D12CommandQueue *>(p_rd->get_driver_resource(RenderingDevice::DRIVER_RESOURCE_COMMAND_QUEUE, RID(), 0));
		if (device == nullptr || godot_queue == nullptr) {
			r_error = "Direct3D 12 handles not available";
			return false;
		}
		return true;
	}

	bool create(int p_count, int p_width, int p_height, String &r_error) override {
		width = p_width;
		height = p_height;
		D3D12_FEATURE_DATA_ARCHITECTURE architecture = {};
		if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE, &architecture, sizeof(architecture)))) {
			uma = architecture.UMA;
		}
		bool copy_first = !uma;
#ifdef DEBUG_ENABLED
		// Tests only: force one way, to exercise both on the same machine.
		char forced[16] = {};
		if (GetEnvironmentVariableA("PLAYTRAIL_VIDEO_D3D12_READBACK", forced, sizeof(forced)) > 0) {
			copy_first = String(forced) == "copy_queue";
		}
#endif
		HRESULT last = S_OK;
		for (int attempt = 0; attempt < 2; attempt++) {
			const bool copy = (attempt == 0) == copy_first;
			if (copy ? _create_copy_mode(p_count, last) : _create_cpu_heap_mode(p_count, last)) {
				return true;
			}
			destroy();
		}
		r_error = vformat("no readable Direct3D 12 capture images on this GPU (0x%08X)", uint32_t(last));
		return false;
	}

	uint64_t native_handle(int p_index) const override {
		return uint64_t(reinterpret_cast<uintptr_t>(images[size_t(p_index)]));
	}

	const uint8_t *read(int p_index, size_t &r_row_pitch) override {
		ID3D12Resource *image = images[size_t(p_index)];
		if (!copy_mode) {
			if (FAILED(image->ReadFromSubresource(cpu_buffer.data(), UINT(width), UINT(cpu_buffer.size()), 0, nullptr))) {
				read_failures++;
			}
			r_row_pitch = size_t(width);
			return cpu_buffer.data();
		}
		r_row_pitch = size_t(footprint.Footprint.RowPitch);
		const uint8_t *data = readback_data + footprint.Offset;
		if (FAILED(allocator->Reset()) || FAILED(list->Reset(allocator, nullptr))) {
			read_failures++;
			return data;
		}
		D3D12_TEXTURE_COPY_LOCATION source = {};
		source.pResource = image;
		source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
		source.SubresourceIndex = 0;
		D3D12_TEXTURE_COPY_LOCATION destination = {};
		destination.pResource = readback;
		destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
		destination.PlacedFootprint = footprint;
		list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
		if (FAILED(list->Close())) {
			read_failures++;
			return data;
		}
		ID3D12CommandList *lists[] = { list };
		copy_queue->ExecuteCommandLists(1, lists);
		fence_value++;
		if (FAILED(copy_queue->Signal(fence, fence_value)) || !_wait(fence, fence_value, 1000)) {
			read_failures++; // the picture may be stale; never wait longer
		}
		return data;
	}

	bool wait_idle() override {
		if (images.empty()) {
			return true;
		}
		// Godot's queue (it wrote the images), then ours (it read them).
		bool done = _wait_queue(godot_queue);
		if (done && copy_queue != nullptr) {
			fence_value++;
			done = SUCCEEDED(copy_queue->Signal(fence, fence_value)) && _wait(fence, fence_value, 500);
		}
		return done;
	}

	void destroy() override {
		for (ID3D12Resource *&image : images) {
			if (image != nullptr && images_mapped) {
				image->Unmap(0, nullptr);
			}
			release(image);
		}
		images.clear();
		images_mapped = false;
		if (readback != nullptr && readback_data != nullptr) {
			readback->Unmap(0, nullptr);
		}
		readback_data = nullptr;
		release(readback);
		release(list);
		release(allocator);
		release(copy_queue);
		release(fence);
		if (event != nullptr) {
			CloseHandle(event);
			event = nullptr;
		}
		fence_value = 0;
		copy_mode = false;
		cpu_buffer.clear();
	}

	void add_stats(Dictionary &r_stats) const override {
		r_stats["d3d12_variant"] = variant;
		r_stats["d3d12_readback"] = copy_mode ? "copy_queue" : "cpu_heap";
		r_stats["d3d12_uma"] = uma;
		r_stats["d3d12_read_failures"] = int64_t(read_failures);
	}

private:
	struct Variant {
		D3D12_RESOURCE_FLAGS flags;
		D3D12_RESOURCE_STATES state;
		const char *name;
	};

	D3D12_RESOURCE_DESC _texture_desc() const {
		D3D12_RESOURCE_DESC desc = {};
		desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
		desc.Width = UINT64(width);
		desc.Height = UINT(height);
		desc.DepthOrArraySize = 1;
		desc.MipLevels = 1;
		desc.Format = DXGI_FORMAT_R8_UNORM;
		desc.SampleDesc.Count = 1;
		desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
		return desc;
	}

	// Creates the images with the first variant the driver accepts. Godot's
	// legacy barriers assume a texture from an extension starts as a render
	// target; with enhanced barriers, it places none on a simultaneous-access
	// texture.
	bool _create_images(int p_count, const D3D12_HEAP_PROPERTIES &p_heap, const Variant *p_variants, int p_variant_count, bool p_map,
			HRESULT &r_last) {
		D3D12_RESOURCE_DESC desc = _texture_desc();
		for (int v = 0; v < p_variant_count; v++) {
			desc.Flags = p_variants[v].flags;
			images.assign(size_t(p_count), nullptr);
			bool ok = true;
			for (ID3D12Resource *&image : images) {
				r_last = device->CreateCommittedResource(&p_heap, D3D12_HEAP_FLAG_NONE, &desc, p_variants[v].state, nullptr, IID_PPV_ARGS(&image));
				if (FAILED(r_last)) {
					image = nullptr;
					ok = false;
					break;
				}
				// ReadFromSubresource needs the texture mapped (no pointer
				// for a texture: the layout is the driver's own).
				if (p_map && FAILED(r_last = image->Map(0, nullptr, nullptr))) {
					release(image);
					ok = false;
					break;
				}
			}
			if (ok) {
				variant = p_variants[v].name;
				images_mapped = p_map;
				return true;
			}
			for (ID3D12Resource *&image : images) {
				if (image != nullptr && p_map) {
					image->Unmap(0, nullptr);
				}
				release(image);
			}
			images.clear();
		}
		return false;
	}

	bool _create_copy_mode(int p_count, HRESULT &r_last) {
		D3D12_HEAP_PROPERTIES heap = {};
		heap.Type = D3D12_HEAP_TYPE_DEFAULT;
		heap.CreationNodeMask = 1;
		heap.VisibleNodeMask = 1;
		// Simultaneous access only: the copy queue reads the images in the
		// common state they decay to after Godot's submission.
		const Variant variants[] = {
			{ D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS | D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
					D3D12_RESOURCE_STATE_RENDER_TARGET, "simultaneous_rt" },
			{ D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS,
					D3D12_RESOURCE_STATE_COMMON, "simultaneous" },
		};
		if (!_create_images(p_count, heap, variants, 2, false, r_last)) {
			return false;
		}
		D3D12_COMMAND_QUEUE_DESC queue_desc = {};
		queue_desc.Type = D3D12_COMMAND_LIST_TYPE_COPY;
		if (FAILED(r_last = device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&copy_queue))) ||
				FAILED(r_last = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COPY, IID_PPV_ARGS(&allocator))) ||
				FAILED(r_last = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_COPY, allocator, nullptr, IID_PPV_ARGS(&list))) ||
				FAILED(r_last = list->Close()) ||
				FAILED(r_last = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) {
			return false;
		}
		event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		if (event == nullptr) {
			return false;
		}
		const D3D12_RESOURCE_DESC texture_desc = _texture_desc();
		UINT64 total_bytes = 0;
		device->GetCopyableFootprints(&texture_desc, 0, 1, 0, &footprint, nullptr, nullptr, &total_bytes);
		if (total_bytes == 0) {
			return false;
		}
		D3D12_HEAP_PROPERTIES readback_heap = {};
		readback_heap.Type = D3D12_HEAP_TYPE_READBACK;
		readback_heap.CreationNodeMask = 1;
		readback_heap.VisibleNodeMask = 1;
		D3D12_RESOURCE_DESC buffer_desc = {};
		buffer_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		buffer_desc.Width = total_bytes;
		buffer_desc.Height = 1;
		buffer_desc.DepthOrArraySize = 1;
		buffer_desc.MipLevels = 1;
		buffer_desc.Format = DXGI_FORMAT_UNKNOWN;
		buffer_desc.SampleDesc.Count = 1;
		buffer_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		if (FAILED(r_last = device->CreateCommittedResource(&readback_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc, D3D12_RESOURCE_STATE_COPY_DEST,
						   nullptr, IID_PPV_ARGS(&readback)))) {
			return false;
		}
		void *mapped = nullptr;
		if (FAILED(r_last = readback->Map(0, nullptr, &mapped))) {
			return false;
		}
		readback_data = static_cast<uint8_t *>(mapped);
		copy_mode = true;
		return true;
	}

	bool _create_cpu_heap_mode(int p_count, HRESULT &r_last) {
		// System memory the CPU reads through its cache; the GPU writes it
		// directly (over PCIe on a discrete GPU).
		D3D12_HEAP_PROPERTIES heap = {};
		heap.Type = D3D12_HEAP_TYPE_CUSTOM;
		heap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_WRITE_BACK;
		heap.MemoryPoolPreference = D3D12_MEMORY_POOL_L0;
		heap.CreationNodeMask = 1;
		heap.VisibleNodeMask = 1;
		const Variant variants[] = {
			{ D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS | D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
					D3D12_RESOURCE_STATE_RENDER_TARGET, "simultaneous_rt" },
			{ D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS,
					D3D12_RESOURCE_STATE_COMMON, "simultaneous" },
			{ D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON, "uav" },
		};
		if (!_create_images(p_count, heap, variants, 3, true, r_last)) {
			return false;
		}
		cpu_buffer.resize(size_t(width) * size_t(height));
		copy_mode = false;
		return true;
	}

	// Waits for p_value on p_fence, p_timeout_msec at most.
	bool _wait(ID3D12Fence *p_fence, UINT64 p_value, DWORD p_timeout_msec) {
		if (p_fence->GetCompletedValue() >= p_value) {
			return true;
		}
		return event != nullptr && SUCCEEDED(p_fence->SetEventOnCompletion(p_value, event)) && WaitForSingleObject(event, p_timeout_msec) == WAIT_OBJECT_0;
	}

	// A fence signalled on a queue after everything it was given. Bounded
	// (rule 2): a stuck GPU keeps the images alive instead.
	bool _wait_queue(ID3D12CommandQueue *p_queue) {
		ID3D12Fence *queue_fence = nullptr;
		if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&queue_fence)))) {
			return false;
		}
		bool done = false;
		HANDLE wait_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		if (wait_event != nullptr && SUCCEEDED(p_queue->Signal(queue_fence, 1))) {
			if (queue_fence->GetCompletedValue() >= 1) {
				done = true;
			} else if (SUCCEEDED(queue_fence->SetEventOnCompletion(1, wait_event))) {
				done = WaitForSingleObject(wait_event, 500) == WAIT_OBJECT_0;
			}
		}
		if (wait_event != nullptr) {
			CloseHandle(wait_event);
		}
		if (done) {
			queue_fence->Release(); // otherwise leaked on purpose: the GPU may still signal it
		}
		return done;
	}

	ID3D12Device *device = nullptr; // Godot's
	ID3D12CommandQueue *godot_queue = nullptr; // Godot's
	std::vector<ID3D12Resource *> images;
	bool images_mapped = false; // CPU heap mode
	int width = 0;
	int height = 0;
	bool uma = false;
	String variant;
	uint64_t read_failures = 0;

	// Copy mode.
	bool copy_mode = false;
	ID3D12CommandQueue *copy_queue = nullptr;
	ID3D12CommandAllocator *allocator = nullptr;
	ID3D12GraphicsCommandList *list = nullptr;
	ID3D12Fence *fence = nullptr;
	UINT64 fence_value = 0;
	HANDLE event = nullptr;
	ID3D12Resource *readback = nullptr;
	uint8_t *readback_data = nullptr;
	D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint = {};

	// CPU heap mode.
	std::vector<uint8_t> cpu_buffer;
};

} // namespace

std::unique_ptr<CaptureImages> make_d3d12_capture_images() {
	return std::make_unique<D3d12CaptureImages>();
}

} // namespace playtrail

#endif // _WIN32
