#include "error_context.hpp"

#include "string.hpp"

#include <algorithm>
#include <stdexcept>

namespace nw {

thread_local ErrorContextBase* error_context_stack = nullptr;

ErrorContextBase::ErrorContextBase(const char* file_, int line_)
    : file{file_}
    , line{line_}
{
    prev = error_context_stack;
    if (error_context_stack) {
        error_context_stack->next = this;
    }
    error_context_stack = this;
}

ErrorContextBase::~ErrorContextBase()
{
    error_context_stack = prev;
}

std::string get_error_context()
{
    ErrorContextBase* current = error_context_stack;
    if (!current) {
        LOG_F(ERROR, "Error context is empty.");
        return {};
    }

    std::vector<std::string> result;
    result.reserve(100);
    while (current) {
        std::string_view fullpath = current->file;
        size_t pos = fullpath.find_last_of("/\\");
        std::string_view basefile = (pos == std::string::npos) ? fullpath : fullpath.substr(pos + 1);
        result.push_back(fmt::format("[ec] {:>23}:{:<6} {}", basefile, current->line, current->to_string()));
        current = current->prev;
    }

    std::reverse(result.begin(), result.end());
    return string::join(result, "\n");
}

std::string error_with_context(std::string_view message)
{
    if (!error_context_stack) { return std::string{message}; }
    const auto context = get_error_context();
    if (message.find(context) != message.npos) { return std::string{message}; }
    return fmt::format("{}\n{}", message, context);
}

void require_with_context(bool condition, std::string_view message)
{
    if (!condition) { throw std::runtime_error(error_with_context(message)); }
}

} // namespace nw
