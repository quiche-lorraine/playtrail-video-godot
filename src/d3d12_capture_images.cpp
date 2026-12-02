// Capture images on Direct3D 12 (Windows only): textures in a custom heap that
// the CPU can read (write-back pages, system memory), on Godot's own device.
// The compute shader writes them in Godot's frame; once that frame's fence
// has passed, the reader thread copies the pixels out with
// ID3D12Resource::ReadFromSubresource. Nothing is added to Godot's queue.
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

class D3d12CaptureImages : public CaptureImages {
public:
	~D3d12CaptureImages() override { destroy(); }

	bool init(RenderingDevice *p_rd, String &r_error) override {
		device = reinterpret_cast<ID3D12Device *>(p_rd->get_driver_resource(RenderingDevice::DRIVER_RESOURCE_LOGICAL_DEVICE, RID(), 0));
		queue = reinterpret_cast<ID3D12CommandQueue *>(p_rd->get_driver_resource(RenderingDevice::DRIVER_RESOURCE_COMMAND_QUEUE, RID(), 0));
		if (device == nullptr || queue == nullptr) {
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

		// System memory the CPU reads through its cache; the GPU writes it
		// directly (over PCIe on a discrete GPU), like a linear host-visible
		// image on Vulkan.
		D3D12_HEAP_PROPERTIES heap = {};
		heap.Type = D3D12_HEAP_TYPE_CUSTOM;
		heap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_WRITE_BACK;
		heap.MemoryPoolPreference = D3D12_MEMORY_POOL_L0;
		heap.CreationNodeMask = 1;
		heap.VisibleNodeMask = 1;

		D3D12_RESOURCE_DESC desc = {};
		desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
		desc.Width = UINT64(p_width);
		desc.Height = UINT(p_height);
		desc.DepthOrArraySize = 1;
		desc.MipLevels = 1;
		desc.Format = DXGI_FORMAT_R8_UNORM;
		desc.SampleDesc.Count = 1;
		desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

		// Godot places no barrier on a texture created for simultaneous access
		// (enhanced barriers); its legacy path assumes a texture from an
		// extension starts as a render target. The first variant the driver
		// accepts is kept.
		struct Variant {
			D3D12_RESOURCE_FLAGS flags;
			D3D12_RESOURCE_STATES state;
			const char *name;
		};
		const Variant variants[] = {
			{ D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS | D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
					D3D12_RESOURCE_STATE_RENDER_TARGET, "simultaneous_rt" },
			{ D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS,
					D3D12_RESOURCE_STATE_COMMON, "simultaneous" },
			{ D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON, "uav" },
		};

		images.assign(size_t(p_count), nullptr);
		HRESULT last = S_OK;
		for (const Variant &v : variants) {
			desc.Flags = v.flags;
			bool ok = true;
			for (ID3D12Resource *&image : images) {
				last = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, v.state, nullptr, IID_PPV_ARGS(&image));
				// ReadFromSubresource needs the texture mapped (no pointer for
				// a texture: the layout is the driver's own).
				if (SUCCEEDED(last) && FAILED(last = image->Map(0, nullptr, nullptr))) {
					image->Release(); // created but not mapped: destroy() only sees mapped images
					image = nullptr;
				}
				if (FAILED(last)) {
					image = nullptr;
					ok = false;
					break;
				}
			}
			if (ok) {
				variant = v.name;
				buffer.resize(size_t(p_width) * size_t(p_height));
				return true;
			}
			destroy();
			images.assign(size_t(p_count), nullptr);
		}
		images.clear();
		r_error = vformat("CPU-readable Direct3D 12 textures are not supported by this GPU (0x%08X)", uint32_t(last));
		return false;
	}

	uint64_t native_handle(int p_index) const override {
		return uint64_t(reinterpret_cast<uintptr_t>(images[size_t(p_index)]));
	}

	const uint8_t *read(int p_index, size_t &r_row_pitch) override {
		ID3D12Resource *image = images[size_t(p_index)];
		if (FAILED(image->ReadFromSubresource(buffer.data(), UINT(width), UINT(buffer.size()), 0, nullptr))) {
			read_failures++;
		}
		r_row_pitch = size_t(width);
		return buffer.data();
	}

	bool wait_idle() override {
		// A fence signalled on Godot's queue after everything it submitted.
		if (queue == nullptr || images.empty()) {
			return true;
		}
		ID3D12Fence *fence = nullptr;
		if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) {
			return false;
		}
		bool done = false;
		HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
		if (event != nullptr && SUCCEEDED(queue->Signal(fence, 1))) {
			if (fence->GetCompletedValue() >= 1) {
				done = true;
			} else if (SUCCEEDED(fence->SetEventOnCompletion(1, event))) {
				// Bounded (rule 2): a stuck GPU keeps the images alive instead.
				done = WaitForSingleObject(event, 500) == WAIT_OBJECT_0;
			}
		}
		if (event != nullptr) {
			CloseHandle(event);
		}
		if (done) {
			fence->Release(); // otherwise leaked on purpose: the GPU may still signal it
		}
		return done;
	}

	void destroy() override {
		for (ID3D12Resource *&image : images) {
			if (image != nullptr) {
				image->Unmap(0, nullptr);
				image->Release();
				image = nullptr;
			}
		}
		images.clear();
	}

	void add_stats(Dictionary &r_stats) const override {
		r_stats["d3d12_variant"] = variant;
		r_stats["d3d12_uma"] = uma;
		r_stats["d3d12_read_failures"] = int64_t(read_failures);
	}

private:
	ID3D12Device *device = nullptr; // Godot's
	ID3D12CommandQueue *queue = nullptr; // Godot's
	std::vector<ID3D12Resource *> images;
	std::vector<uint8_t> buffer;
	int width = 0;
	int height = 0;
	bool uma = false;
	String variant;
	uint64_t read_failures = 0;
};

} // namespace

std::unique_ptr<CaptureImages> make_d3d12_capture_images() {
	return std::make_unique<D3d12CaptureImages>();
}

} // namespace playtrail

#endif // _WIN32
