// Equation layout in the manner of TeX and Word's math: variables in mathematical italic,
// operators spaced, fractions centred on the maths axis, scripts and limits reduced.
#include "core/typography/math_layout.hpp"

#include <algorithm>
#include <cmath>

namespace wf {
namespace {
constexpr auto mathFamily = "Cambria Math";

// Mathematical italic for Latin and lower-case Greek letters (U+1D434...; h is U+210E).
std::u16string mathItalic(const std::u16string &text) {
    std::u16string out;
    const auto append = [&](char32_t c) {
        if (c < 0x10000) {
            out.push_back(static_cast<char16_t>(c));
        } else {
            c -= 0x10000;
            out.push_back(static_cast<char16_t>(0xD800 + (c >> 10)));
            out.push_back(static_cast<char16_t>(0xDC00 + (c & 0x3FF)));
        }
    };
    for (const auto c : text) {
        if (c == u'h')
            append(0x210E);
        else if (c >= u'a' && c <= u'z')
            append(0x1D44E + (c - u'a'));
        else if (c >= u'A' && c <= u'Z')
            append(0x1D434 + (c - u'A'));
        else if (c >= 0x3B1 && c <= 0x3C9)
            append(0x1D6FC + (c - 0x3B1));
        else
            append(c);
    }
    return out;
}

bool binaryOperator(char16_t c) {
    switch (c) {
    case u'+': case u'-': case u'−': case u'±': case u'∓': case u'×': case u'÷':
    case u'⋅': case u'∪': case u'∩':
        return true;
    default:
        return false;
    }
}
bool relation(char16_t c) {
    switch (c) {
    case u'=': case u'<': case u'>': case u'≤': case u'≥': case u'≠': case u'≈':
    case u'≡': case u'→': case u'←': case u'∈': case u'∉': case u'⊂':
    case u'⊃':
        return true;
    default:
        return false;
    }
}
bool limitsAboveBelow(char16_t c) { // integrals keep their limits at the side
    return !(c >= 0x222B && c <= 0x2233);
}

class Setter {
  public:
    Setter(Shaper &shaper, const CharacterStyle &style, bool display)
        : shaper_(shaper), style_(style), display_(display) {
        style_.family = mathFamily;
        style_.bold = style_.italic = style_.underline = style_.strike = false;
        style_.caps = style_.smallCaps = false;
        style_.baseline = TextBaseline::Normal;
        style_.spacing = 0;
        style_.highlight = 0;
        style_.theme = {};
    }

    MathBox node(const MathNode &n, double size, int level) {
        switch (n.kind) {
        case MathNode::Kind::Row: return row(n, size, level);
        case MathNode::Kind::Text: return textNode(n.text, size);
        case MathNode::Kind::Literal: return text(n.text, size);
        case MathNode::Kind::Fraction: return fraction(n, size, level);
        case MathNode::Kind::Scripts: return scripts(node(n.children[0], size, level), n.children[1], n.children[2], size, level);
        case MathNode::Kind::Radical: return radical(n, size, level);
        case MathNode::Kind::Delimiter: return delimiter(n, size, level);
        case MathNode::Kind::Nary: return nary(n, size, level);
        case MathNode::Kind::Matrix: return matrix(n, size, level);
        }
        return {};
    }

  private:
    Shaper &shaper_;
    CharacterStyle style_;
    bool display_;

    static double scriptSize(double size) { return std::max(1.0, size * 0.7); }
    static double axis(double size) { return size * 0.25; }
    static double thickness(double size) { return std::max(0.4, size * 0.05); }

    static void place(MathBox &into, MathBox box, double dx, double dy) {
        for (auto &run : box.runs) {
            for (auto &glyph : run.glyphs)
                glyph.x += dx, glyph.y += dy;
            into.runs.push_back(std::move(run));
        }
        for (auto rule : box.rules) {
            rule.x0 += dx, rule.x1 += dx, rule.y0 += dy, rule.y1 += dy;
            into.rules.push_back(rule);
        }
        into.ascent = std::max(into.ascent, box.ascent - dy);
        into.descent = std::max(into.descent, box.descent + dy);
        into.width = std::max(into.width, dx + box.width);
    }

    MathBox text(const std::u16string &value, double size) {
        MathBox box;
        if (value.empty())
            return box;
        auto style = style_;
        style.size = size;
        Paragraph piece;
        piece.runs = {Run(value, style)};
        const auto shaped = shaper_.shape(piece, 0, value.size());
        for (auto run : shaped.runs) {
            for (auto &glyph : run.glyphs)
                glyph.x += run.x;
            run.x = 0;
            box.runs.push_back(std::move(run));
        }
        box.width = shaped.width;
        box.ascent = shaped.ascent;
        box.descent = shaped.descent;
        return box;
    }

    MathBox textNode(const std::u16string &value, double size) {
        if (value.empty())
            return {};
        const bool letters = std::ranges::all_of(value, [](char16_t c) {
            return (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || (c >= 0x3B1 && c <= 0x3C9);
        });
        if (letters && !mathFunctionName(value))
            return text(mathItalic(value), size);
        if (value == u"-")
            return text(u"−", size);
        return text(value, size);
    }

    MathBox row(const MathNode &n, double size, int level) {
        MathBox box;
        bool previousOperand = false;
        for (std::size_t i = 0; i < n.children.size(); ++i) {
            const auto &child = n.children[i];
            const bool single = child.kind == MathNode::Kind::Text && child.text.size() == 1;
            const bool op = single && binaryOperator(child.text[0]);
            const bool rel = single && relation(child.text[0]);
            // Binary operators between operands and relations get space; a leading sign doesn't.
            // Inside fractions and scripts the spaces are narrower.
            const double gap = rel ? size * (level > 0 ? 0.17 : 0.28)
                               : (op && previousOperand) ? size * (level > 0 ? 0.12 : 0.22)
                                                         : 0;
            auto part = node(child, size, level);
            if (gap > 0)
                box.width += gap;
            place(box, std::move(part), box.width, 0);
            if (gap > 0)
                box.width += gap;
            // A function name is followed by a thin space before its argument.
            if (child.kind == MathNode::Kind::Text && mathFunctionName(child.text))
                box.width += size * 0.17;
            previousOperand = !(op || rel);
        }
        if (n.children.empty())
            box.ascent = size * 0.7, box.descent = size * 0.2, box.width = size * 0.3; // a place to type
        return box;
    }

    MathBox fraction(const MathNode &n, double size, int level) {
        const double partSize = display_ && level == 0 ? size : std::max(scriptSize(size), size * 0.8);
        auto numerator = node(n.children[0], partSize, level + 1);
        auto denominator = node(n.children[1], partSize, level + 1);
        const double t = thickness(size), gap = size * 0.12, pad = size * 0.1;
        const double width = std::max(numerator.width, denominator.width) + 2 * pad;
        const double bar = -axis(size);
        MathBox box;
        const double nw = numerator.width, nd = numerator.descent, dw = denominator.width, da = denominator.ascent;
        place(box, std::move(numerator), (width - nw) / 2, bar - t / 2 - gap - nd);
        place(box, std::move(denominator), (width - dw) / 2, bar + t / 2 + gap + da);
        box.rules.push_back({pad / 2, bar, width - pad / 2, bar, t});
        box.width = width;
        box.ascent = std::max(box.ascent, -bar + t);
        return box;
    }

    MathBox scripts(MathBox base, const MathNode &sub, const MathNode &sup, double size, int level) {
        const double small = scriptSize(size);
        MathBox box;
        const double baseWidth = base.width, baseAscent = base.ascent, baseDescent = base.descent;
        place(box, std::move(base), 0, 0);
        double width = baseWidth;
        if (!sup.empty()) {
            auto s = node(sup, small, level + 1);
            const double shift = std::max(size * 0.38, baseAscent - s.ascent * 0.6);
            width = std::max(width, baseWidth + size * 0.05 + s.width);
            place(box, std::move(s), baseWidth + size * 0.05, -shift);
        }
        if (!sub.empty()) {
            auto s = node(sub, small, level + 1);
            const double shift = std::max(size * 0.2, baseDescent * 0.5 + s.ascent * 0.5);
            width = std::max(width, baseWidth + size * 0.02 + s.width);
            place(box, std::move(s), baseWidth + size * 0.02, shift);
        }
        box.width = width;
        return box;
    }

    MathBox radical(const MathNode &n, double size, int level) {
        auto body = node(n.children[0], size, level);
        const double t = thickness(size), gap = size * 0.12;
        const double top = -(std::max(body.ascent, size * 0.65) + gap + t);
        const double bottom = std::max(body.descent, size * 0.15);
        const double sign = size * 0.55;
        double lead = 0;
        MathBox box;
        if (!n.children[1].empty()) { // the degree sits in the crook of the sign
            auto degree = node(n.children[1], std::max(1.0, size * 0.5), level + 2);
            lead = std::max(0.0, degree.width - sign * 0.35);
            const double dw = degree.width, dd = degree.descent;
            place(box, std::move(degree), lead + sign * 0.35 - dw, top * 0.45 - dd);
        }
        const double x0 = lead, mid = top * 0.35;
        box.rules.push_back({x0, mid, x0 + sign * 0.2, mid + t * 1.5, t});
        box.rules.push_back({x0 + sign * 0.2, mid + t * 1.5, x0 + sign * 0.45, bottom, t * 1.4});
        box.rules.push_back({x0 + sign * 0.45, bottom, x0 + sign, top, t});
        const double bw = body.width;
        place(box, std::move(body), x0 + sign + size * 0.05, 0);
        box.rules.push_back({x0 + sign, top, x0 + sign + bw + size * 0.15, top, t});
        box.width = x0 + sign + bw + size * 0.2;
        box.ascent = std::max(box.ascent, -top + t);
        box.descent = std::max(box.descent, bottom + t);
        return box;
    }

    // A bracket or operator glyph scaled to `height`, centred on the maths axis.
    MathBox stretched(const std::u16string &glyph, double size, double height) {
        const double glyphSize = std::max(size, height / 1.15);
        auto box = text(glyph, glyphSize);
        const double centre = -(box.ascent - box.descent) / 2;
        const double dy = -axis(size) - centre;
        MathBox out;
        place(out, std::move(box), 0, dy);
        return out;
    }

    MathBox delimiter(const MathNode &n, double size, int level) {
        auto body = node(n.children[0], size, level);
        // Symmetric about the axis, covering the body.
        const double half = std::max(body.ascent - axis(size), body.descent + axis(size));
        const double height = std::max(size, 2 * half);
        MathBox box;
        auto open = stretched(n.text.substr(0, 1), size, height);
        const double ow = open.width;
        place(box, std::move(open), 0, 0);
        const double bw = body.width;
        place(box, std::move(body), ow, 0);
        auto close = stretched(n.text.substr(1, 1), size, height);
        place(box, std::move(close), ow + bw, 0);
        return box;
    }

    MathBox nary(const MathNode &n, double size, int level) {
        const bool large = display_ && level == 0;
        auto op = stretched(n.text, size, size * (large ? 1.6 : 1.15));
        MathBox box;
        double x = 0;
        if (large && limitsAboveBelow(n.text[0])) {
            auto lower = node(n.children[0], scriptSize(size), level + 1);
            auto upper = node(n.children[1], scriptSize(size), level + 1);
            const double width = std::max({op.width, lower.width, upper.width});
            const double oa = op.ascent, od = op.descent, ow = op.width;
            const double lw = lower.width, la = lower.ascent, uw = upper.width, ud = upper.descent;
            place(box, std::move(op), (width - ow) / 2, 0);
            if (!n.children[0].empty())
                place(box, std::move(lower), (width - lw) / 2, od + size * 0.1 + la);
            if (!n.children[1].empty())
                place(box, std::move(upper), (width - uw) / 2, -oa - size * 0.1 - ud);
            x = width;
        } else {
            auto withScripts = scripts(std::move(op), n.children[0], n.children[1], size, level);
            x = withScripts.width;
            place(box, std::move(withScripts), 0, 0);
        }
        x += size * 0.15;
        auto body = node(n.children[2], size, level);
        place(box, std::move(body), x, 0);
        return box;
    }

    MathBox matrix(const MathNode &n, double size, int level) {
        std::vector<std::vector<MathBox>> cells;
        std::vector<double> widths, ascents, descents;
        for (const auto &r : n.children) {
            cells.emplace_back();
            double ascent = 0, descent = 0;
            for (std::size_t c = 0; c < r.children.size(); ++c) {
                auto cell = node(r.children[c], size, level);
                if (widths.size() <= c)
                    widths.push_back(0);
                widths[c] = std::max(widths[c], cell.width);
                ascent = std::max(ascent, cell.ascent);
                descent = std::max(descent, cell.descent);
                cells.back().push_back(std::move(cell));
            }
            ascents.push_back(ascent);
            descents.push_back(descent);
        }
        const double columnGap = size * 0.8, rowGap = size * 0.3;
        double height = 0;
        for (std::size_t r = 0; r < cells.size(); ++r)
            height += ascents[r] + descents[r] + (r ? rowGap : 0);
        MathBox box;
        double y = -axis(size) - height / 2;
        for (std::size_t r = 0; r < cells.size(); ++r) {
            y += ascents[r];
            double x = 0;
            for (std::size_t c = 0; c < cells[r].size(); ++c) {
                const double w = cells[r][c].width;
                place(box, std::move(cells[r][c]), x + (widths[c] - w) / 2, y);
                x += widths[c] + columnGap;
            }
            y += descents[r] + rowGap;
        }
        double width = 0;
        for (const auto w : widths)
            width += w;
        box.width = width + columnGap * (widths.empty() ? 0 : widths.size() - 1);
        return box;
    }
};
} // namespace

MathBox layoutEquation(Shaper &shaper, const Equation &equation, const CharacterStyle &style) {
    Setter setter(shaper, style, equation.display);
    auto box = setter.node(parseLinearMath(equation.linear), style.size, 0);
    // A little room either side, as Word leaves around an inline equation.
    const double margin = style.size * 0.05;
    for (auto &run : box.runs)
        for (auto &glyph : run.glyphs)
            glyph.x += margin;
    for (auto &rule : box.rules)
        rule.x0 += margin, rule.x1 += margin;
    box.width += 2 * margin;
    return box;
}
} // namespace wf
