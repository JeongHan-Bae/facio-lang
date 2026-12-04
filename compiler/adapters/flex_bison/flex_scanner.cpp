#include "flex_scanner.hpp"
#include "scanner_codes.hpp"

#include <cstddef>
#include <mutex>
#include <new>

struct yy_buffer_state;
using YY_BUFFER_STATE = yy_buffer_state*;
namespace facio::compiler::adapters::generated {
YY_BUFFER_STATE scan_bytes(const char* bytes, std::size_t length);
void delete_buffer(YY_BUFFER_STATE buffer);
int lex();
}

namespace facio::compiler::adapters {
std::size_t scanner_offset = 0;
std::size_t token_begin = 0;
}

namespace {

std::mutex scanner_mutex;

class FlexBuffer final {
public:
    explicit FlexBuffer(std::string_view source)
        : buffer_(facio::compiler::adapters::generated::scan_bytes(source.data(), source.size())) {
        if (buffer_ == nullptr) throw std::bad_alloc{};
    }

    FlexBuffer(const FlexBuffer&) = delete;
    FlexBuffer& operator=(const FlexBuffer&) = delete;

    ~FlexBuffer() noexcept {
        facio::compiler::adapters::generated::delete_buffer(buffer_);
    }

private:
    YY_BUFFER_STATE buffer_;
};

} // namespace

namespace facio::compiler::adapters {

ports::ScanResult FlexScanner::scan(std::string_view source) noexcept {
    if (!scanner_source_size_supported(source.size())) {
        return jh::meta::unexpected{CompileError::source_too_large};
    }
    try {
        std::lock_guard lock(scanner_mutex);
        scanner_offset = 0;
        token_begin = 0;
        FlexBuffer buffer{source};
        domain::TokenSequence result;
        for (int code = generated::lex(); code != 0; code = generated::lex()) {
            const auto begin = static_cast<std::uint32_t>(token_begin);
            const auto end = static_cast<std::uint32_t>(scanner_offset);
            result.push_back({token_kind(code), {begin, end}, source.substr(begin, end - begin)});
        }
        const auto end = static_cast<std::uint32_t>(source.size());
        result.push_back({domain::TokenKind::end, {end, end}, {}});
        return result;
    } catch (const std::bad_alloc&) {
        return jh::meta::unexpected{CompileError::out_of_memory};
    } catch (...) {
        return jh::meta::unexpected{CompileError::internal_error};
    }
}

} // namespace facio::compiler::adapters
