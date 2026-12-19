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
class Runtime {
public:
    Runtime(GuestMemory guest, Layout layout, std::filesystem::path asset_root);
    ~Runtime();
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;

    // Explicit opaque guest references. Objects never contain host pointers.
    Word make_string(std::string text);
    Word register_class(std::string binary_name);
    Word register_object(Word class_handle);
    using Method = std::function<Result(Word receiver, const std::vector<Word>& arguments)>;
    bool register_method(Word class_handle, std::string name, std::string descriptor,
                         bool is_static, Method call);
    std::optional<std::string> string_value(Word handle) const;
    // Optional callback into the runner's shared guest FD namespace.
    void set_asset_fd_opener(std::function<std::optional<int>(const std::filesystem::path&)> opener);
    Word asset_manager() const;
    Result jni(unsigned index, const Arguments& args);
    Result vm(unsigned index, const Arguments& args);
    Result asset(std::string_view name, const Arguments& args);
    const std::string& diagnostic() const;
private:
    struct State;
    std::unique_ptr<State> state_;
};
} // namespace swordfare::android
