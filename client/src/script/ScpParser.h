#pragma once

#include "resource/ResourceProvider.h"

#include <cstddef>
#include <span>
#include <string>
#include <unordered_map>
#include <string_view>
#include <utility>
#include <vector>

namespace dhsh {

struct ScpParseOptions {
    std::size_t max_input_bytes = 16U * 1024U * 1024U;
    std::size_t max_nodes = 32768;
    std::size_t max_depth = 128;
    std::size_t max_include_depth = 32;
    std::size_t max_files = 1024;
    std::size_t max_total_decoded_bytes = 64U * 1024U * 1024U;
};

struct ScpNode {
    std::string kind;
    std::string type;
    std::string source_file;
    std::size_t line = 0;
    std::vector<std::pair<std::string, std::string>> properties;
    std::vector<ScpNode> children;

    const std::string* property(std::string_view name) const;
};

struct ScpLoadDiagnostics {
    double resource_read_ms = 0.0;
    double nz_decode_ms = 0.0;
    double parse_ms = 0.0;
    double include_resolve_ms = 0.0;
    std::size_t files = 0;
    std::size_t includes = 0;
};

struct ScpDocument {
    std::string source_file;
    std::string encoding;
    std::vector<std::string> includes;
    std::vector<std::pair<std::string, std::string>> properties;
    std::vector<ScpNode> windows;
    std::vector<std::string> warnings;
    std::vector<std::string> scripts;
    std::vector<std::string> free_text;
    // Numeric #define name -> canonical decimal value collected from this
    // file and (for load()) its included SCP files.
    std::unordered_map<std::string, std::string> defines;
};

class ScpParser {
public:
    static ScpDocument parse(std::span<const std::byte> data,
        std::string source_file = "<memory>", ScpParseOptions options = {});
    static ScpDocument load(ResourceProvider& resources, std::string source_file,
        ScpParseOptions options = {}, ScpLoadDiagnostics* diagnostics = nullptr);
};

std::string scp_unquote(std::string_view value);

} // namespace dhsh
