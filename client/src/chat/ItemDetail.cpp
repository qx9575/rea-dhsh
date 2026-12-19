#include "chat/ItemDetail.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstddef>
#include <utility>

namespace dhsh {
namespace {

unsigned char nibble(char value) {
    return static_cast<unsigned char>(
        (static_cast<unsigned char>(value) - 1U) & 0x0FU);
}

bool decode_packed(std::string_view text, std::vector<unsigned char>* out) {
    if (text.size() % 2 != 0) {
        return false;
    }
    out->clear();
    out->reserve(text.size() / 2);
    for (std::size_t index = 0; index + 1 < text.size(); index += 2) {
        const unsigned char low = nibble(text[index]);
        const unsigned char high = nibble(text[index + 1]);
        out->push_back(static_cast<unsigned char>(low | (high << 4)));
    }
    return true;
}

std::uint16_t read_u16(const std::vector<unsigned char>& bytes, std::size_t offset) {
    return static_cast<std::uint16_t>(
        static_cast<std::uint16_t>(bytes[offset])
        | (static_cast<std::uint16_t>(bytes[offset + 1]) << 8));
}

std::uint32_t read_u32(const std::vector<unsigned char>& bytes, std::size_t offset) {
    return static_cast<std::uint32_t>(bytes[offset])
        | (static_cast<std::uint32_t>(bytes[offset + 1]) << 8)
        | (static_cast<std::uint32_t>(bytes[offset + 2]) << 16)
        | (static_cast<std::uint32_t>(bytes[offset + 3]) << 24);
}

int hex_digit(char value) {
    if (value >= '0' && value <= '9') {
        return value - '0';
    }
    if (value >= 'a' && value <= 'f') {
        return value - 'a' + 10;
    }
    if (value >= 'A' && value <= 'F') {
        return value - 'A' + 10;
    }
    return -1;
}

} // namespace

std::string chat_gbk_to_utf8(std::string_view gbk) {
    if (gbk.empty()) {
        return {};
    }
    const int wide_length = MultiByteToWideChar(936, 0, gbk.data(),
        static_cast<int>(gbk.size()), nullptr, 0);
    if (wide_length <= 0) {
        return std::string(gbk);
    }
    std::wstring wide(static_cast<std::size_t>(wide_length), L'\0');
    MultiByteToWideChar(936, 0, gbk.data(), static_cast<int>(gbk.size()),
        wide.data(), wide_length);
    const int utf8_length = WideCharToMultiByte(CP_UTF8, 0, wide.data(),
        wide_length, nullptr, 0, nullptr, nullptr);
    if (utf8_length <= 0) {
        return std::string(gbk);
    }
    std::string utf8(static_cast<std::size_t>(utf8_length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), wide_length,
        utf8.data(), utf8_length, nullptr, nullptr);
    return utf8;
}

std::vector<std::string> split_csv_fields(std::string_view line) {
    std::vector<std::string> fields;
    std::size_t begin = 0;
    while (begin <= line.size()) {
        const std::size_t comma = line.find(',', begin);
        const std::size_t end = comma == std::string_view::npos ? line.size() : comma;
        fields.emplace_back(line.substr(begin, end - begin));
        if (comma == std::string_view::npos) {
            break;
        }
        begin = comma + 1;
    }
    return fields;
}

std::vector<ChatItemRecord> parse_chat_item_records(std::string_view raw_meta) {
    std::vector<ChatItemRecord> records;
    if (raw_meta.size() < 4) {
        return records;
    }
    int count = 0;
    for (std::size_t index = 0; index < 4; ++index) {
        const int digit = hex_digit(raw_meta[index]);
        if (digit < 0) {
            return records;
        }
        count = (count << 4) | digit;
    }
    if (count < 1 || count > 15) {
        return records;
    }
    std::size_t position = 4;
    for (int number = 0; number < count; ++number) {
        if (raw_meta.size() - position < 92) {
            break;
        }
        std::vector<unsigned char> header;
        if (!decode_packed(raw_meta.substr(position, 16), &header)
            || header.size() < 8) {
            break;
        }
        const std::uint16_t record_size = read_u16(header, 0);
        if (record_size < 92 || raw_meta.size() - position < record_size) {
            break;
        }
        const std::uint16_t tag = read_u16(header, 2);
        ChatItemRecord record;
        record.kind = static_cast<std::uint16_t>(tag & 0xF000U);
        record.link_id = static_cast<std::uint16_t>(tag & 0x0FFFU);
        record.raw_size = record_size;
        record.instance_id = read_u32(header, 4);
        if (record.kind == 0) {
            std::vector<unsigned char> body;
            if (!decode_packed(raw_meta.substr(position + 16, 76), &body)
                || body.size() < 38) {
                break;
            }
            record.type_code = read_u32(body, 0x00);
            record.count_value = read_u32(body, 0x04);
            record.price = read_u32(body, 0x08);
            record.durability = read_u16(body, 0x0c);
            record.durability_max = read_u16(body, 0x0e);
            record.star_count = body[0x10];
            record.star_base = body[0x11];
            record.bind_mode = body[0x12];
            record.bind_count = body[0x13];
            record.flags = read_u32(body, 0x14);
            record.item_id = read_u32(body, 0x18);
            record.req_level = body[0x1c];
            record.extra = read_u32(body, 0x1d);
            record.quality = body[0x21];
            record.reserved_a = read_u16(body, 0x22);
            record.reserved_b = read_u16(body, 0x24);
            record.tail = chat_gbk_to_utf8(raw_meta.substr(
                position + 92, static_cast<std::size_t>(record_size) - 92));
        }
        records.push_back(std::move(record));
        position += record_size;
    }
    return records;
}

} // namespace dhsh
