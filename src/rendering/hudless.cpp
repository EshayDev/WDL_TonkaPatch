#include "rendering/hudless.hpp"

#include <cstring>

#include <array>
#include <atomic>
#include <mutex>
#include <safetyhook.hpp>
#include <wrl/client.h>

namespace {
    using Microsoft::WRL::ComPtr;
    // Legion renders UI directly onto the swapchain. Learn each RTV from
    // repeated RT -> Present transitions, then copy before its first UI draw.
    // Never keep a COM reference on a game backbuffer across ResizeBuffers.
    struct Capture {
        SafetyHookMid                close, ui, batch, submitA, submitB;
        uintptr_t                    queue {};
        DWORD                        copyThread {};
        std::array<SafetyHookMid, 4> draws;
        std::array<SafetyHookMid, 4> targets;
        std::mutex                   mutex;
        std::atomic_bool             armed {};
        // A hint only: collisions take the lock and check the actual list and RTV.
        std::atomic<uint64_t> candidates {};
        static uint64_t bit(uintptr_t list) { return 1ull << (((list >> 4) ^ (list >> 12)) & 63); }
        struct Binding {
            uintptr_t list {}, handle {};
        };
        std::array<Binding, 512> bindings {};
        struct Slot {
            ID3D12Resource        *image {};
            ComPtr<ID3D12Resource> color;
            uintptr_t              handle {};
            unsigned               matches {};
            uintptr_t              endList {};
            bool                   ordered {}, ambiguous {};
        };
        std::array<Slot, 8> slots {};
        uintptr_t           uiResource {}, recorded {};
        Slot               *copied {};
        bool                ready {}, allocationFailed {};
        Binding            *binding(uintptr_t list) {
            // Keep list keys until Present. A recycled hole before an active key
            // would cause lookup to create a second, empty record for that list.
            for (auto &b : bindings)
                if (!b.list || b.list == list) {
                    b.list = list;
                    return &b;
                }
            return nullptr;
        }
        void bind(SafetyHookContext &c, bool alt) {
            if (!armed)
                return;
            std::lock_guard guard(mutex);
            if (!armed)
                return;
            auto *b = binding(c.rdi);
            if (!b)
                return;
            b->handle = unsigned(alt ? c.rax : c.rdx) == 1 && c.r8
                            ? *reinterpret_cast<const uintptr_t *>(c.r8)
                            : 0;
            if (!copied && b->handle)
                for (auto &s : slots)
                    if (s.handle == b->handle && s.matches >= 2) {
                        candidates.fetch_or(bit(c.rdi));
                        break;
                    }
        }
        void draw(SafetyHookContext &c) {
            if (!(candidates.load() & bit(c.rcx)) || !c.rcx)
                return;
            std::lock_guard guard(mutex);
            if (!armed || copied)
                return;
            auto *b = binding(c.rcx);
            if (!b || !b->handle)
                return;
            Slot *slot = nullptr;
            for (auto &s : slots)
                if (s.handle == b->handle) {
                    if (slot || s.matches < 2 || !s.color)
                        return;
                    slot = &s;
                }
            if (!slot)
                return;
            if (uintptr_t(slot->image) != uiResource)
                return;
            auto *list = reinterpret_cast<ID3D12GraphicsCommandList *>(c.rcx);
            if (list->GetType() != D3D12_COMMAND_LIST_TYPE_DIRECT)
                return;
            D3D12_RESOURCE_BARRIER barriers[2] {};
            barriers[0].Transition = {slot->image,
                                      0,
                                      D3D12_RESOURCE_STATE_RENDER_TARGET,
                                      D3D12_RESOURCE_STATE_COPY_SOURCE};
            barriers[1].Transition = {slot->color.Get(),
                                      0,
                                      D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                                      D3D12_RESOURCE_STATE_COPY_DEST};
            list->ResourceBarrier(2, barriers);
            list->CopyResource(slot->color.Get(), slot->image);
            for (auto &v : barriers)
                std::swap(v.Transition.StateAfter, v.Transition.StateBefore);
            list->ResourceBarrier(2, barriers);
            copied     = slot;
            recorded   = c.rcx;
            candidates = 0;
        }
        // The workers can record the transition before the UI copy. Compare
        // command lists in queue submission order, not CPU recording order.
        void submit(uintptr_t q, unsigned n, uintptr_t array) {
            if (!armed || !array || !n || n > 4096)
                return;
            std::lock_guard guard(mutex);
            if (!armed || !queue || q != queue)
                return;
            if (!copied)
                return;
            const auto tid   = GetCurrentThreadId();
            auto       lists = reinterpret_cast<ID3D12CommandList *const *>(array);
            for (unsigned i = 0; i < n; ++i) {
                auto list = uintptr_t(lists[i]);
                if (list == recorded)
                    copyThread = tid;
                if (list == copied->endList && copyThread == tid)
                    copied->ordered = true;
            }
        }
        void finish(SafetyHookContext &c, bool closing = true) {
            if (!armed || !c.r8 || unsigned(c.rdx) > 4096)
                return;
            std::lock_guard guard(mutex);
            if (!armed)
                return;
            auto *b   = binding(c.rcx);
            auto *bar = reinterpret_cast<const D3D12_RESOURCE_BARRIER *>(c.r8);
            for (unsigned i = 0; i < unsigned(c.rdx); ++i) {
                if (bar[i].Type != D3D12_RESOURCE_BARRIER_TYPE_TRANSITION || bar[i].Flags)
                    continue;
                auto &t = bar[i].Transition;
                if (!t.pResource || t.StateBefore != D3D12_RESOURCE_STATE_RENDER_TARGET ||
                    t.StateAfter != D3D12_RESOURCE_STATE_PRESENT)
                    continue;
                for (auto &s : slots)
                    if (s.image == t.pResource) {
                        if (s.endList && s.endList != c.rcx)
                            s.ambiguous = true;
                        s.endList = c.rcx;
                        if (closing && b && b->handle) {
                            if (s.handle != b->handle) {
                                s.handle  = b->handle;
                                s.matches = 0;
                            }
                            ++s.matches;
                        }
                    }
            }
            if (closing && b)
                b->handle = 0;
        }
        bool validate() const {
            return copied && copied->endList && !copied->ambiguous && copied->matches >= 2 &&
                   (recorded == copied->endList || copied->ordered);
        }
        void clear_frame() {
            copyThread = 0;
            candidates = 0;
            uiResource = recorded = 0;
            copied                = nullptr;
            bindings.fill({});
            for (auto &s : slots) {
                s.endList = 0;
                s.ordered = s.ambiguous = false;
            }
        }
        void reset() {
            std::lock_guard guard(mutex);
            armed            = false;
            allocationFailed = false;
            queue            = 0;
            clear_frame();
            slots = {};
        }
        ID3D12Resource *take(IDXGISwapChain *chain, ID3D12CommandQueue *direct, bool prepared) {
            std::lock_guard guard(mutex);
            if (allocationFailed || (!prepared && !armed))
                return nullptr;
            ID3D12Resource *result = nullptr;
            if (prepared && armed && queue == uintptr_t(direct) && validate()) {
                ComPtr<IDXGISwapChain3> sc;
                ComPtr<ID3D12Resource>  bb;
                if (SUCCEEDED(chain->QueryInterface(IID_PPV_ARGS(&sc))) &&
                    SUCCEEDED(sc->GetBuffer(sc->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&bb))) &&
                    bb.Get() == copied->image)
                    result = copied->color.Get();
            }
            clear_frame();
            queue = uintptr_t(direct);
            if (!prepared)
                armed = false;
            else if (!armed) {
                armed            = allocate(chain);
                allocationFailed = !armed;
            }
            return result;
        }
        bool allocate(IDXGISwapChain *chain) {
            DXGI_SWAP_CHAIN_DESC desc {};
            if (FAILED(chain->GetDesc(&desc)) || desc.BufferCount > slots.size())
                return false;
            for (UINT i = 0; i < desc.BufferCount; ++i) {
                ComPtr<ID3D12Resource> image;
                if (FAILED(chain->GetBuffer(i, IID_PPV_ARGS(&image))))
                    return false;
                auto &s = slots[i];
                if (s.image == image.Get() && s.color)
                    continue;
                auto d = image->GetDesc();
                if ((d.Format != DXGI_FORMAT_R8G8B8A8_UNORM &&
                     d.Format != DXGI_FORMAT_B8G8R8A8_UNORM) ||
                    d.DepthOrArraySize != 1 || d.MipLevels != 1 || d.SampleDesc.Count != 1)
                    return false;
                ComPtr<ID3D12Device> device;
                if (FAILED(image->GetDevice(IID_PPV_ARGS(&device))))
                    return false;
                d.Flags = D3D12_RESOURCE_FLAG_NONE;
                D3D12_HEAP_PROPERTIES heap {};
                heap.Type             = D3D12_HEAP_TYPE_DEFAULT;
                heap.CreationNodeMask = heap.VisibleNodeMask = 1;
                s                                            = {};
                if (FAILED(device->CreateCommittedResource(
                        &heap,
                        D3D12_HEAP_FLAG_NONE,
                        &d,
                        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
                        nullptr,
                        IID_PPV_ARGS(&s.color))))
                    return false;
                s.image = image.Get();
            }
            return true;
        }
    };
    // Hooks have process lifetime, like the renderer. Do not release GPU objects in DllMain.
    Capture *capture {};
} // namespace

void hudless::reset() {
    if (capture)
        capture->reset();
}

ID3D12Resource *hudless::take(IDXGISwapChain *chain, ID3D12CommandQueue *queue, bool prepared) {
    return capture && capture->ready ? capture->take(chain, queue, prepared) : nullptr;
}

void hudless::install(BYTE *base, spdlog::logger &log) {
    if (capture)
        return;
    constexpr BYTE b[] {0x48,
                        0x8b,
                        3,
                        0x48,
                        0x89,
                        0xd9,
                        0x49,
                        0x89,
                        0xf8,
                        0xff,
                        0x90,
                        0xd0,
                        0,
                        0,
                        0,
                        0x48,
                        0x8b,
                        3};
    constexpr BYTE
        u[] {0xc7, 0x44, 0x24, 0x20, 3, 0, 0, 0, 0x4c, 0x89, 0xd1, 0xe8, 0x23, 0xb8, 8, 0, 0x90};
    constexpr BYTE draw[] {0x41, 0xb8, 1, 0, 0, 0, 0x45, 0x89, 0xf1, 0xff, 0x50, 0x60};
    if (memcmp(base + 0x770a5ef, b, sizeof b) || memcmp(base + 0x732d89d, u, sizeof u) ||
        memcmp(base + 0x7717bc3, draw, sizeof draw)) {
        log.warn("Unknown HUDless sites. Using ordinary frame generation.");
        return;
    }
    capture = new Capture;
    constexpr BYTE
        a[] {0x48, 0x8b, 0x49, 0x18, 0x48, 0x8b, 0x01, 0xff, 0x90, 0xd0, 0, 0, 0, 0x83, 0xff, 3};
    constexpr BYTE
        qa[] {0x8b, 0x47, 8, 0x48, 0x8b, 0x1a, 0x48, 0x89, 0xd1, 0x89, 0xc2, 0xff, 0x53, 0x50};
    constexpr BYTE
        qb[] {0x4c, 0x89, 0xe1, 0x8b, 0x94, 0x24, 0x60, 1, 0, 0, 0x4d, 0x89, 0xe8, 0xff, 0x50, 0x50};
    if (!memcmp(base + 0x7704935, a, sizeof a))
        capture->batch = safetyhook::create_mid(base + 0x770493c, [](SafetyHookContext &c) {
            capture->finish(c, false);
        });
    if (!memcmp(base + 0x7705bf0, qa, sizeof qa))
        capture->submitA = safetyhook::create_mid(base + 0x7705bf6, [](SafetyHookContext &c) {
            capture->submit(c.rdx, unsigned(c.rax), c.r8);
        });
    if (!memcmp(base + 0x7726e8b, qb, sizeof qb))
        capture->submitB = safetyhook::create_mid(base + 0x7726e8e, [](SafetyHookContext &c) {
            capture->submit(c.rcx, *reinterpret_cast<const unsigned *>(c.rsp + 0x160), c.r13);
        });
    capture->close =
        safetyhook::create_mid(base + 0x770a5f8, [](SafetyHookContext &c) { capture->finish(c); });
    // Hook argument setup only. Never relocate the three-byte indirect draws.
    constexpr unsigned sites[] {0x7717bc3, 0x7717f7b, 0x771816b, 0x7718c28};
    constexpr BYTE signatures[][12] {{0x41, 0xb8, 1, 0, 0, 0, 0x45, 0x89, 0xf1, 0xff, 0x50, 0x60},
                                     {0x41, 0xb8, 1, 0, 0, 0, 0xff, 0x50, 0x68},
                                     {0xc7, 0x44, 0x24, 0x28, 0, 0, 0, 0, 0xff, 0x50, 0x68},
                                     {0x44, 0x89, 0xfa, 0x45, 0x89, 0xf1, 0xff, 0x50, 0x60}};
    constexpr unsigned lengths[] {12, 9, 11, 9};
    for (unsigned i = 0; i < 4; ++i) {
        if (!memcmp(base + sites[i], signatures[i], lengths[i]))
            capture->draws[i] = safetyhook::create_mid(base + sites[i], [](SafetyHookContext &c) {
                capture->draw(c);
            });
    }
    constexpr unsigned binds[] {0x7715a37, 0x7715d8e, 0x7715f29, 0x7716628};
    constexpr BYTE     normal[] {0x48, 0x89, 0xf9, 0x45, 0x31, 0xc9, 0xff, 0x90, 0x70, 1, 0, 0};
    constexpr BYTE
        alt[] {0x48, 0x89, 0xf9, 0x89, 0xc2, 0x45, 0x31, 0xc9, 0x41, 0xff, 0x92, 0x70, 1, 0, 0};
    const auto bind = +[](SafetyHookContext &c) {
        capture->bind(c, false);
    };
    const auto bindAlt = +[](SafetyHookContext &c) {
        capture->bind(c, true);
    };
    for (unsigned i = 0; i < 4; ++i) {
        auto *p = base + binds[i];
        if (!memcmp(p, i == 2 ? alt : normal, i == 2 ? sizeof alt : sizeof normal))
            capture->targets[i] = safetyhook::create_mid(p, i == 2 ? bindAlt : bind);
    }
    capture->ui    = safetyhook::create_mid(base + 0x732d89d, [](SafetyHookContext &c) {
        if (!capture->armed)
            return;
        uintptr_t wrapper {}, image {};
        if (c.rsi && ReadProcessMemory(GetCurrentProcess(), (void *)c.rsi, &wrapper, 8, nullptr) &&
            wrapper &&
            ReadProcessMemory(GetCurrentProcess(), (void *)(wrapper + 0x48), &image, 8, nullptr)) {
            std::lock_guard guard(capture->mutex);
            if (capture->armed)
                capture->uiResource = image;
        }
    });
    capture->ready = capture->ui && capture->close && capture->batch && capture->submitA &&
                     capture->submitB;
    for (unsigned i = 0; i < 4; ++i)
        capture->ready = capture->ready && capture->draws[i] && capture->targets[i];
    if (!capture->ready)
        log.warn("Incomplete HUDless hooks. Using ordinary frame generation.");
    else
        log.info("HUDless scene capture installed");
}
