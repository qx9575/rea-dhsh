#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dhsh {

// One record inside the hidden chat item-detail block that follows the 0x04
// control byte in a 0x303f text.  Layout and nibble packing were recovered
// from Game.exe 1.50.42 (0x488570 caller / 0x48e0b0 record parser).
struct ChatItemRecord {
    std::uint16_t kind = 0;      // tag & 0xF000 (0 = ItemInfo)
    std::uint16_t link_id = 0;   // tag & 0x0FFF, matches <I{link_id} [...]>
    std::uint16_t raw_size = 0;  // declared record size (header + body + tail)
    std::uint32_t instance_id = 0;
    std::uint32_t type_code = 0;
    std::uint32_t count_value = 0;
    std::uint32_t price = 0;
    std::uint16_t durability = 0;
    std::uint16_t durability_max = 0;
    std::uint8_t star_count = 0; // body[0x10]: filled star count (0 => 10 empty)
    std::uint8_t star_base = 0;  // body[0x11]: filled star image base index
    std::uint8_t bind_mode = 0;
    std::uint8_t bind_count = 0;
    std::uint32_t flags = 0;
    std::uint32_t item_id = 0;
    std::uint8_t req_level = 0;
    std::uint32_t extra = 0;
    std::uint8_t quality = 0;
    std::uint16_t reserved_a = 0;
    std::uint16_t reserved_b = 0;
    std::string tail; // GBK tail converted to UTF-8 (may carry #color marks)
};

// Parses the raw bytes after the 0x04 control byte.  Invalid records stop the
// scan; the already decoded records are kept.
std::vector<ChatItemRecord> parse_chat_item_records(std::string_view raw_meta);

// CP936 -> UTF-8 (invalid sequences fall back to a byte-preserving string).
std::string chat_gbk_to_utf8(std::string_view gbk);

// Minimal comma splitter for the GBK item tables (fields never contain a
// half-width comma per their header notes).
std::vector<std::string> split_csv_fields(std::string_view line);

} // namespace dhsh
