#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace swordfare::android {
using Word = std::uint64_t;
using Arguments = std::array<Word,8>;
using Result = std::optional<Word>;
struct GuestMemory {
    std::function<bool(Word,void*,std::size_t)> read;
    std::function<bool(Word,const void*,std::size_t)> write;
};
struct Layout {
    Word env = 0, vm = 0, heap = 0;
    std::size_t heap_size = 0;
};
struct AssetOverlays {
    // Root directories containing resources/. Search global first, then the one
    // explicitly selected mod, then the stock AssetManager root.
    std::filesystem::path global_root, selected_mod_root;
    static constexpr std::size_t max_instance_roots = 32;
    std::vector<std::filesystem::path> instance_roots{};
};
struct AssetIoStats {
    std::uint64_t opens=0, bytes_read=0, materializations=0;
};
class Runtime {
public:
    Runtime(GuestMemory guest, Layout layout, std::filesystem::path asset_root,
            AssetOverlays overlays = {}, bool resource_directory = false);
    ~Runtime();
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;

    // Explicit opaque guest references. Objects never contain host pointers.
    Word make_string(std::string text);
    // Scoped host-to-native text callback. The stock callback copies the
    // string but does not release its UTF buffer.
    Word begin_text_callback(std::string text, Word scratch, std::size_t capacity);
    void end_text_callback(Word handle);
    Word register_class(std::string binary_name);
    Word register_object(Word class_handle);
    bool register_device_profile();
    bool register_null_static_object(Word class_handle,std::string name,std::string descriptor);
    using Method = std::function<Result(Word receiver, const std::vector<Word>& arguments)>;
    bool register_method(Word class_handle, std::string name, std::string descriptor,
                         bool is_static, Method call);
    std::optional<std::string> string_value(Word handle) const;
    // Optional callback into the runner's shared guest FD namespace.
    // Receives the selected absolute file, including an overlay when it wins.
    // The runner must independently verify against its pinned read-only roots;
    // never pass the guest a host fd or reinterpret a miss as a stock file.
    void set_asset_fd_opener(std::function<std::optional<int>(const std::filesystem::path&)> opener);
    Word asset_manager() const;
    std::size_t asset_overlay_hits() const;
    AssetIoStats asset_io_stats() const;
    Result jni(unsigned index, const Arguments& args);
    Result vm(unsigned index, const Arguments& args);
    Result asset(std::string_view name, const Arguments& args);
    const std::string& diagnostic() const;
private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace swordfare::android
