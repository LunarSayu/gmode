#pragma once

#include <Geode/Geode.hpp>

#include <atomic>
#include <thread>
#include <unordered_map>
#include <unordered_set>

// Samples the main thread every millisecond and counts how often each function was on its stack.
// Functions are logged as module + offset; look the offsets up in GeometryDash.bro.
namespace autotest {
    class Profiler {
    public:
        void start() {
            DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &m_main, 0, FALSE, DUPLICATE_SAME_ACCESS);
            m_running = true;
            m_thread = std::thread([this] {
                while (m_running) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    sample();
                }
            });
        }

        void stop() {
            if (!m_running.exchange(false)) {
                return;
            }
            m_thread.join();
            CloseHandle(m_main);
            std::vector<std::pair<int, uintptr_t>> top;
            for (auto [function, count] : m_inclusive) {
                top.emplace_back(count, function);
            }
            std::ranges::sort(top, std::greater{});
            for (size_t i = 0; i < std::min<size_t>(top.size(), 90); ++i) {
                auto [count, function] = top[i];
                HMODULE module = nullptr;
                char path[MAX_PATH] = "?";
                GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                    reinterpret_cast<LPCSTR>(function), &module);
                GetModuleFileNameA(module, path, MAX_PATH);
                geode::log::info("profile: {:5.1f}% total {:5.1f}% self {} 0x{:x}", 100.0 * count / m_samples,
                    100.0 * m_self[function] / m_samples, std::filesystem::path(path).filename().string(),
                    function - reinterpret_cast<uintptr_t>(module));
            }
        }

    private:
        static constexpr int DEPTH = 48;

        void sample() {
            uintptr_t functions[DEPTH];
            int depth = 0;
            // Nothing in here may allocate: the suspended thread could be holding the heap lock.
            if (SuspendThread(m_main) == static_cast<DWORD>(-1)) {
                return;
            }
            CONTEXT context{};
            context.ContextFlags = CONTEXT_FULL;
            if (GetThreadContext(m_main, &context)) {
                while (context.Rip && depth < DEPTH) {
                    DWORD64 base = 0;
                    auto* entry = RtlLookupFunctionEntry(context.Rip, &base, nullptr);
                    if (!entry) {
                        // A leaf function without unwind data only has the return address on the stack.
                        if (depth > 0) {
                            break;
                        }
                        functions[depth++] = context.Rip;
                        context.Rip = *reinterpret_cast<DWORD64*>(context.Rsp);
                        context.Rsp += 8;
                        continue;
                    }
                    functions[depth++] = base + entry->BeginAddress;
                    void* handler = nullptr;
                    DWORD64 frame = 0;
                    RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, context.Rip, entry, &context, &handler, &frame, nullptr);
                }
            }
            ResumeThread(m_main);
            ++m_samples;
            if (depth > 0) {
                ++m_self[functions[0]];
            }
            for (auto function : std::unordered_set<uintptr_t>(functions, functions + depth)) {
                ++m_inclusive[function];
            }
        }

        HANDLE m_main = nullptr;
        std::atomic<bool> m_running = false;
        std::thread m_thread;
        std::unordered_map<uintptr_t, int> m_inclusive;
        std::unordered_map<uintptr_t, int> m_self;
        int m_samples = 0;
    };
}
