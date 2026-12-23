#include "ui/RichText.h"

#include "render/SoftwareRenderer.h"
#include "ui/ControlCommon.h"

#include <algorithm>
#include <cctype>
#include <utility>

namespace dhsh {
using namespace ctl_detail;

namespace {

std::string upper_str(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](char c) {
        return static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    });
    return out;
}

std::optional<std::string> tag_attr(std::string_view tag_body, std::string_view key) {
    const std::string upper_tag = upper_str(tag_body);
    const std::string upper_key = upper_str(key);
    std::size_t pos = 0;
    while (pos < upper_tag.size()) {
        const std::size_t found = upper_tag.find(upper_key, pos);
        if (found == std::string::npos) return std::nullopt;
        if (found > 0 && (std::isalnum(static_cast<unsigned char>(upper_tag[found - 1]))
                || upper_tag[found - 1] == '_')) {
            pos = found + upper_key.size();
            continue;
        }
        std::size_t p = found + upper_key.size();
        while (p < tag_body.size() && (tag_body[p] == ' ' || tag_body[p] == '\t')) ++p;
        if (p >= tag_body.size() || tag_body[p] != '=') {
            pos = found + upper_key.size();
            continue;
        }
        ++p;
        while (p < tag_body.size() && (tag_body[p] == ' ' || tag_body[p] == '\t')) ++p;
        if (p >= tag_body.size()) return std::nullopt;
        if (tag_body[p] == '"') {
            const std::size_t close = tag_body.find('"', p + 1);
            if (close == std::string_view::npos) return std::nullopt;
            return std::string(tag_body.substr(p + 1, close - p - 1));
        }
        std::size_t end = p;
        while (end < tag_body.size() && tag_body[end] != ' ' && tag_body[end] != '\t'
            && tag_body[end] != '>' && tag_body[end] != '/') {
            ++end;
        }
        return std::string(tag_body.substr(p, end - p));
    }
    return std::nullopt;
}

std::size_t utf8_char_len(const std::string& s, std::size_t pos) {
    const std::size_t next = utf8_advance(s, pos, 1);
    return next > pos ? next - pos : 1;
}

} // namespace

RichText::RichText(Widget& widget) : widget_(widget), text_(widget.text()) {
    const ScpNode& node = widget.node();
    auto_scroll_ = parse_int_prop(node, "AUTOSCROLL", 0);
    text_color_ = scp_color_property(node, "TEXTCOLOR").value_or(RGB(255, 255, 255));
}

void RichText::set_text(const std::string& utf8) {
    text_ = utf8;
    layout_dirty_ = true;
    hovered_link_index_ = -1;
    pressed_link_index_ = -1;
    hovered_link_.reset();
}

void RichText::append_text(const std::string& utf8) {
    if (utf8.empty()) return;
    text_ += utf8;
    layout_dirty_ = true;
}

void RichText::clear_text() {
    set_text("");
    scroll_offset_ = 0;
}

void RichText::set_line_height(int height) noexcept {
    line_height_ = std::max(4, height);
    layout_dirty_ = true;
}

int RichText::visible_line_capacity() const {
    return std::max(1, client_area_rel(widget_).height / std::max(1, line_height_));
}

int RichText::max_scroll_offset() const {
    ensure_layout();
    return std::max(0, static_cast<int>(lines_.size()) - visible_line_capacity());
}

void RichText::set_scroll_offset(int offset) {
    scroll_offset_ = std::clamp(offset, 0, max_scroll_offset());
}

bool RichText::scroll_by(int lines) {
    if (lines == 0 || max_scroll_offset() <= 0) return false;
    const int before = scroll_offset_;
    set_scroll_offset(scroll_offset_ + lines);
    return scroll_offset_ != before;
}

std::size_t RichText::line_count() const {
    ensure_layout();
    return lines_.size();
}

LogicalRect RichText::client_area() const {
    return client_area_rel(widget_);
}

LogicalRect RichText::client_area_abs() const {
    return ctl_detail::client_area_abs(widget_);
}

int RichText::content_height() const {
    ensure_layout();
    return static_cast<int>(lines_.size()) * line_height_;
}

void RichText::ensure_layout() const {
    if (!layout_dirty_) return;
    layout_dirty_ = false;
    lines_.clear();
    link_hits_.clear();

    const LogicalRect client_rel = client_area_rel(widget_);
    const int max_w = client_rel.width > 0 ? client_rel.width : 1000000;

    struct StyledRun {
        std::string text;
        Style style;
    };
    std::vector<std::vector<StyledRun>> logical_lines(1);
    Style cur;
    cur.color = text_color_;
    struct Frame {
        std::string tag;
        Style prev;
    };
    std::vector<Frame> stack;

    auto append_run = [&](std::string_view piece) {
        if (piece.empty()) return;
        auto& vec = logical_lines.back();
        if (!vec.empty() && vec.back().style.link == cur.link
            && vec.back().style.link_url == cur.link_url
            && vec.back().style.color == cur.color
            && vec.back().style.up_color == cur.up_color
            && vec.back().style.down_color == cur.down_color) {
            vec.back().text.append(piece);
        } else {
            vec.push_back({std::string(piece), cur});
        }
    };

    const std::string& src = text_;
    std::size_t pos = 0;
    std::size_t plain_start = 0;
    while (pos < src.size()) {
        if (src[pos] == '\n' || src[pos] == '\r') {
            append_run(std::string_view(src).substr(plain_start, pos - plain_start));
            if (src[pos] == '\r' && pos + 1 < src.size() && src[pos + 1] == '\n') ++pos;
            logical_lines.emplace_back();
            ++pos;
            plain_start = pos;
            continue;
        }
        if (src[pos] == '<') {
            const std::size_t close = src.find('>', pos);
            if (close != std::string::npos && close - pos <= 512) {
                const std::string_view tag(src.data() + pos + 1, close - pos - 1);
                const std::string tag_trim = trim_copy(tag);
                const std::string tag_upper = upper_str(tag_trim);
                if (tag_upper == "BR") {
                    append_run(std::string_view(src).substr(plain_start, pos - plain_start));
                    logical_lines.emplace_back();
                    pos = close + 1;
                    plain_start = pos;
                    continue;
                }
                if (tag_upper == "INFO" || tag_upper.rfind("INFO ", 0) == 0) {
                    append_run(std::string_view(src).substr(plain_start, pos - plain_start));
                    stack.push_back({"INFO", cur});
                    if (const auto c = tag_attr(tag_trim, "COLOR")) {
                        cur.color = parse_color_value(*c, {cur.color, 255U}).color;
                    }
                    pos = close + 1;
                    plain_start = pos;
                    continue;
                }
                if (tag_upper == "HTTP" || tag_upper.rfind("HTTP ", 0) == 0) {
                    append_run(std::string_view(src).substr(plain_start, pos - plain_start));
                    stack.push_back({"HTTP", cur});
                    cur.link = true;
                    if (const auto l = tag_attr(tag_trim, "LINK")) cur.link_url = *l;
                    if (const auto c = tag_attr(tag_trim, "COLOR")) {
                        cur.color = parse_color_value(*c, {cur.color, 255U}).color;
                    } else {
                        cur.color = RGB(96, 160, 255);
                    }
                    if (const auto c = tag_attr(tag_trim, "UPCOLOR")) {
                        cur.up_color = parse_color_value(*c, {cur.up_color, 255U}).color;
                    }
                    if (const auto c = tag_attr(tag_trim, "DOWNCOLOR")) {
                        cur.down_color = parse_color_value(*c, {cur.down_color, 255U}).color;
                    }
                    pos = close + 1;
                    plain_start = pos;
                    continue;
                }
                if (tag_upper == "/INFO" || tag_upper == "/HTTP") {
                    const std::string closing = upper_str(tag_trim.substr(1));
                    append_run(std::string_view(src).substr(plain_start, pos - plain_start));
                    for (int k = static_cast<int>(stack.size()) - 1; k >= 0; --k) {
                        if (stack[static_cast<std::size_t>(k)].tag == closing) {
                            cur = stack[static_cast<std::size_t>(k)].prev;
                            stack.resize(static_cast<std::size_t>(k));
                            break;
                        }
                    }
                    pos = close + 1;
                    plain_start = pos;
                    continue;
                }
            }
        }
        pos += utf8_char_len(src, pos);
    }
    append_run(std::string_view(src).substr(plain_start));

    auto flush_span = [](LaidLine& line, PlacedSpan span) {
        if (span.text.empty()) return;
        if (!line.spans.empty()) {
            PlacedSpan& last = line.spans.back();
            if (last.style.color == span.style.color && last.style.link == span.style.link
                && last.style.link_url == span.style.link_url
                && last.style.up_color == span.style.up_color
                && last.style.down_color == span.style.down_color
                && last.x + last.width == span.x) {
                last.text += span.text;
                last.width += span.width;
                return;
            }
        }
        line.spans.push_back(std::move(span));
    };

    for (const auto& logical : logical_lines) {
        LaidLine line;
        int pen_x = 0;
        if (logical.empty()) {
            lines_.push_back(LaidLine{});
            continue;
        }
        for (const StyledRun& run : logical) {
            PlacedSpan chunk;
            chunk.style = run.style;
            int chunk_w = 0;
            for (std::size_t p = 0; p < run.text.size();) {
                const std::size_t len = utf8_char_len(run.text, p);
                const std::string_view ch(run.text.data() + p, len);
                const int cw = measure_ui_text_width(ch);
                if (max_w < 1000000 && pen_x + chunk_w + cw > max_w
                    && (pen_x > 0 || chunk_w > 0)) {
                    chunk.x = pen_x;
                    chunk.width = chunk_w;
                    pen_x += chunk_w;
                    flush_span(line, std::move(chunk));
                    chunk = PlacedSpan{};
                    chunk.style = run.style;
                    chunk_w = 0;
                    if (pen_x > 0) {
                        lines_.push_back(std::move(line));
                        line = LaidLine{};
                        pen_x = 0;
                    }
                }
                chunk.text.append(ch);
                chunk_w += cw;
                p += len;
            }
            if (!chunk.text.empty()) {
                chunk.x = pen_x;
                chunk.width = chunk_w;
                pen_x += chunk_w;
                flush_span(line, std::move(chunk));
            }
        }
        lines_.push_back(std::move(line));
    }
    if (lines_.empty()) lines_.push_back(LaidLine{});

    const LogicalRect client_abs = ctl_detail::client_area_abs(widget_);
    const int first_line = std::clamp(scroll_offset_, 0, std::max(0, static_cast<int>(lines_.size()) - 1));
    for (int li = first_line; li < static_cast<int>(lines_.size()); ++li) {
        const int screen_y = client_abs.y + (li - first_line) * line_height_;
        if (screen_y >= client_abs.y + client_abs.height) break;
        for (const PlacedSpan& ps : lines_[static_cast<std::size_t>(li)].spans) {
            if (!ps.style.link || ps.style.link_url.empty()) continue;
            link_hits_.push_back({ps.style.link_url, ps.text,
                {client_abs.x + ps.x, screen_y, ps.width, line_height_},
                ps.style.color, ps.style.up_color, ps.style.down_color});
        }
    }
}

std::optional<std::string> RichText::link_at(LogicalPoint point) const {
    ensure_layout();
    for (const LinkHit& hit : link_hits_) {
        if (hit.rect.contains(point)) return hit.link;
    }
    return std::nullopt;
}

int RichText::link_span_index_at(LogicalPoint point) const {
    ensure_layout();
    for (std::size_t i = 0; i < link_hits_.size(); ++i) {
        if (link_hits_[i].rect.contains(point)) return static_cast<int>(i);
    }
    return -1;
}

std::optional<RichText::LinkHit> RichText::hovered_link_info() const {
    ensure_layout();
    if (hovered_link_index_ < 0
        || hovered_link_index_ >= static_cast<int>(link_hits_.size())) {
        return std::nullopt;
    }
    return link_hits_[static_cast<std::size_t>(hovered_link_index_)];
}

bool RichText::on_left_down(LogicalPoint point) {
    if (!widget_.visible() || !widget_.enabled()) return false;
    ensure_layout();
    pressed_link_index_ = link_span_index_at(point);
    return widget_.hit_bounds().contains(point);
}

bool RichText::on_left_up(LogicalPoint point) {
    if (!widget_.enabled()) return false;
    ensure_layout();
    const int released = link_span_index_at(point);
    if (pressed_link_index_ >= 0 && pressed_link_index_ == released
        && released < static_cast<int>(link_hits_.size())) {
        const LinkHit hit = link_hits_[static_cast<std::size_t>(released)];
        last_clicked_link_ = hit.link;
        if (link_handler_) link_handler_(hit.link, hit.text);
    }
    pressed_link_index_ = -1;
    return false;
}

bool RichText::on_mouse_move(LogicalPoint point) {
    ensure_layout();
    const int next = widget_.enabled() ? link_span_index_at(point) : -1;
    const bool changed = next != hovered_link_index_;
    hovered_link_index_ = next;
    hovered_link_.reset();
    if (next >= 0 && next < static_cast<int>(link_hits_.size())) {
        hovered_link_ = link_hits_[static_cast<std::size_t>(next)].link;
    }
    return changed;
}

bool RichText::on_wheel(int delta) {
    if (delta == 0 || max_scroll_offset() <= 0) return false;
    int lines = delta / 120;
    if (lines == 0) lines = delta > 0 ? 1 : -1;
    return scroll_by(-lines);
}

bool RichText::render(SoftwareRenderer& renderer) {
    if (!widget_.visible() || !widget_.supported()) return false;
    ensure_layout();
    const LogicalRect client = client_area_abs();
    const LogicalRect clip = intersect_rect(client, renderer_clip(renderer));
    if (clip.width <= 0 || clip.height <= 0 || lines_.empty()) return false;

    bool changed = false;
    const int first = std::clamp(scroll_offset_, 0, std::max(0, static_cast<int>(lines_.size()) - 1));
    for (int li = first; li < static_cast<int>(lines_.size()); ++li) {
        const int line_y = client.y + (li - first) * line_height_;
        if (line_y >= clip.y + clip.height) break;
        const LogicalRect line_clip = intersect_rect({client.x, line_y, client.width, line_height_}, clip);
        if (line_clip.height <= 0) continue;
        for (const PlacedSpan& ps : lines_[static_cast<std::size_t>(li)].spans) {
            if (ps.text.empty()) continue;
            COLORREF color = ps.style.color;
            bool is_link_span = false;
            if (ps.style.link) {
                for (std::size_t hi = 0; hi < link_hits_.size(); ++hi) {
                    const LinkHit& lh = link_hits_[hi];
                    if (lh.rect.x == client.x + ps.x && lh.rect.y == line_y) {
                        is_link_span = true;
                        if (hi == static_cast<std::size_t>(pressed_link_index_)) {
                            color = ps.style.down_color;
                        } else if (hi == static_cast<std::size_t>(hovered_link_index_)) {
                            color = ps.style.up_color;
                        }
                        break;
                    }
                }
                if (!is_link_span) {
                    // Span outside visible link hit window: draw normal color.
                }
            }
            const int sx = client.x + ps.x;
            if (sx >= line_clip.x + line_clip.width) continue;
            const LogicalRect bounds{sx, line_y, ps.width + 12, line_height_ + 4};
            const Image img = rasterize_text_image(ps.text, bounds, line_clip, color);
            if (img.width != 0 && img.height != 0) {
                changed = renderer.draw(img, line_clip.x, line_clip.y) || changed;
            }
            if (ps.style.link) {
                changed = fill_rect_clipped(renderer,
                    {sx, line_y + line_height_ - 2, ps.width, 1}, line_clip, color, 220) || changed;
            }
        }
    }
    return changed;
}

} // namespace dhsh
