#include "skills/CalcSkill.hpp"

#include "Utterance.hpp"

#include <array>
#include <cctype>
#include <cmath>
#include <format>
#include <limits>
#include <span>

namespace hc {
namespace {

HC_REGISTER_SKILL({.name = "calc",
                   .description = "exact sums and unit conversions: \"what's 17 times 23\", \"convert 5 miles to km\"",
                   .summary = "do sums and unit conversions",
                   .group = "Everyday",
                   .priority = 25,
                   .make = [](const SkillContext&) { return std::make_unique<CalcSkill>(); }});

void ReplaceAll(std::string& s, std::string_view from, std::string_view to) {
    for (std::size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + to.size())) {
        s.replace(at, from.size(), to);
    }
}

/// Symbols to words, so NormalizeRequest keeps their meaning: "12*3" -> "12 times 3".
std::string Prepare(std::string_view raw) {
    std::string s;
    for (char c : raw) s.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    ReplaceAll(s, "\xC3\x97", " times ");         // ×
    ReplaceAll(s, "\xC3\xB7", " divided by ");    // ÷
    ReplaceAll(s, "\xE2\x88\x92", " minus ");     // −
    ReplaceAll(s, "\xE2\x88\x9A", " square root of ");  // √
    std::string out;
    auto digit = [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; };
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        const char prev = i > 0 ? s[i - 1] : ' ';
        const char next = i + 1 < s.size() ? s[i + 1] : ' ';
        switch (c) {
            case ',':
                if (digit(prev) && digit(next)) continue;  // 1,000
                out.push_back(' ');
                break;
            case '*': out += " times "; break;
            case '/': out += " over "; break;
            case '^': out += " to the power of "; break;
            case '+': out += " plus "; break;
            case '%': out += " percent "; break;
            case '=': case '(': case ')': case '?': case '!': out.push_back(' '); break;
            case '-':
                // "-5" is a number, "12 - 5" and "12-5" subtract, "twenty-five" is one number.
                if (digit(next) && !digit(prev) && (prev == ' ' || i == 0)) out.push_back('-');
                else if (digit(prev) || prev == ' ') out += " minus ";
                else out.push_back(' ');
                break;
            default:
                // "5x3": x between digits means times.
                if (c == 'x' && digit(prev) && digit(next)) out += " times ";
                else out.push_back(c);
        }
    }
    std::string n = NormalizeRequest(out);
    static constexpr std::array<std::string_view, 17> kLeadIns{
        "what is ",   "what's ",    "whats ",   "calculate ",  "compute ",      "how much is ",
        "work out ",  "tell me ",   "what does ", "what do ",  "solve ",        "evaluate ",
        "the answer to ", "the result of ", "hey ", "so ", "and "};
    StripAllPrefixes(n, kLeadIns);
    for (std::string_view tail : {" equal", " equals", " make", " come to", " is"}) StripSuffix(n, tail);
    return n;
}

class Parser {
public:
    explicit Parser(std::vector<std::string> t) : t_(std::move(t)) {}

    std::optional<CalcResult> Run() {
        auto v = Expr();
        if (!v || pos_ != t_.size() || ops_ == 0) return std::nullopt;
        if (!error_.empty()) return CalcResult{.ok = false, .value = 0, .error = error_};
        if (!std::isfinite(*v)) return CalcResult{.ok = false, .value = 0, .error = "That number is too big for me."};
        return CalcResult{.ok = true, .value = *v, .error = {}};
    }

private:
    bool Accept(std::initializer_list<std::string_view> words) {
        std::size_t i = pos_;
        for (auto w : words) {
            if (i >= t_.size() || t_[i] != w) return false;
            ++i;
        }
        pos_ = i;
        return true;
    }

    std::optional<double> Expr() {
        auto v = Term();
        while (v) {
            if (Accept({"plus"}) || Accept({"add"}) || Accept({"and"})) {
                auto r = Term();
                if (!r) return std::nullopt;
                *v += *r;
            } else if (Accept({"minus"}) || Accept({"take", "away"}) || Accept({"less"}) || Accept({"subtract"})) {
                auto r = Term();
                if (!r) return std::nullopt;
                *v -= *r;
            } else {
                break;
            }
            ++ops_;
        }
        return v;
    }

    std::optional<double> Term() {
        auto v = Power();
        while (v) {
            if (Accept({"times"}) || Accept({"x"}) || Accept({"multiplied", "by"}) || Accept({"multiply", "by"})) {
                auto r = Power();
                if (!r) return std::nullopt;
                *v *= *r;
            } else if (Accept({"divided", "by"}) || Accept({"over"}) || Accept({"divide", "by"})) {
                auto r = Power();
                if (!r) return std::nullopt;
                if (*r == 0) error_ = "You can't divide by zero.";
                else *v /= *r;
            } else if (Accept({"mod"}) || Accept({"modulo"})) {
                auto r = Power();
                if (!r) return std::nullopt;
                if (*r == 0) error_ = "You can't divide by zero.";
                else *v = std::fmod(*v, *r);
            } else {
                break;
            }
            ++ops_;
        }
        return v;
    }

    std::optional<double> Power() {
        auto v = Unary();
        while (v) {
            if (Accept({"to", "the", "power", "of"}) || Accept({"raised", "to", "the", "power", "of"}) ||
                Accept({"raised", "to"}) || Accept({"to", "the"})) {
                auto r = Unary();
                if (!r) return std::nullopt;
                Accept({"power"});  // "to the 3rd power"
                *v = std::pow(*v, *r);
            } else if (Accept({"squared"})) {
                *v = *v * *v;
            } else if (Accept({"cubed"})) {
                *v = *v * *v * *v;
            } else {
                break;
            }
            ++ops_;
        }
        return v;
    }

    std::optional<double> Unary() {
        if (Accept({"minus"}) || Accept({"negative"})) {
            auto v = Unary();
            if (v) *v = -*v;
            return v;
        }
        Accept({"the"});
        if (Accept({"square", "root", "of"}) || Accept({"root", "of"})) {
            auto v = Unary();
            if (!v) return std::nullopt;
            ++ops_;
            if (*v < 0) error_ = "That isn't a real number.";
            else *v = std::sqrt(*v);
            return v;
        }
        if (Accept({"cube", "root", "of"})) {
            auto v = Unary();
            if (!v) return std::nullopt;
            ++ops_;
            *v = std::cbrt(*v);
            return v;
        }
        auto n = Number();
        if (!n) return std::nullopt;
        if (Accept({"percent", "of"})) {  // "15 percent of 80"
            auto of = Unary();
            if (!of) return std::nullopt;
            ++ops_;
            return *n / 100.0 * *of;
        }
        if (Accept({"percent"})) return *n / 100.0;
        return n;
    }

    std::optional<double> Number() {
        if (pos_ >= t_.size()) return std::nullopt;
        // Whisper writes ordinals in "to the 3rd power".
        std::string w = t_[pos_];
        for (std::string_view suffix : {"st", "nd", "rd", "th"}) {
            if (w.size() > 2 && std::isdigit(static_cast<unsigned char>(w.front())) && w.ends_with(suffix)) {
                w.resize(w.size() - 2);
                auto copy = t_;
                copy[pos_] = w;
                if (auto n = ParseNumberAt(copy, pos_)) {
                    pos_ = n->next;
                    return n->value;
                }
            }
        }
        if (t_[pos_] == "a" || t_[pos_] == "an") return std::nullopt;  // "a dog" isn't 1 dog here
        if (t_[pos_].size() > 1 && t_[pos_].front() == '-') {  // "-5"
            auto copy = t_;
            copy[pos_].erase(0, 1);
            auto n = ParseNumberAt(copy, pos_);
            if (!n || n->next != pos_ + 1) return std::nullopt;
            ++pos_;
            return -n->value;
        }
        auto n = ParseNumberAt(t_, pos_);
        if (!n) return std::nullopt;
        pos_ = n->next;
        double v = n->value;
        for (;;) {
            if (Accept({"thousand"})) v *= 1e3;
            else if (Accept({"million"})) v *= 1e6;
            else if (Accept({"billion"})) v *= 1e9;
            else if (Accept({"point"})) {  // "three point one four"
                std::string digits;
                while (pos_ < t_.size()) {
                    auto d = ParseNumberAt(t_, pos_);
                    if (!d || d->value < 0 || d->value > 9 || d->value != std::floor(d->value) || d->next != pos_ + 1) break;
                    digits += static_cast<char>('0' + static_cast<int>(d->value));
                    ++pos_;
                }
                if (digits.empty()) return std::nullopt;
                v += std::stod("0." + digits) * (v < 0 ? -1 : 1);
            } else {
                break;
            }
        }
        return v;
    }

    std::vector<std::string> t_;
    std::size_t pos_ = 0;
    int ops_ = 0;
    std::string error_;
};

// --- units -----------------------------------------------------------------

enum class Dim { Length, Mass, Volume, Temperature, Speed, Time, Area, Data };

struct Unit {
    Dim dim;
    double factor;  // in the dimension's base unit (metre, kilogram, litre, kelvin, m/s, second, m², byte)
    double offset;  // temperature: base = value * factor + offset
    std::string_view singular;
    std::string_view plural;
    std::initializer_list<std::string_view> aliases;
};

const std::array<Unit, 47>& Units() {
    static const std::array<Unit, 47> kUnits{{
        {Dim::Length, 0.001, 0, "millimetre", "millimetres", {"millimeter", "millimeters", "mm"}},
        {Dim::Length, 0.01, 0, "centimetre", "centimetres", {"centimeter", "centimeters", "cm", "cms"}},
        {Dim::Length, 1, 0, "metre", "metres", {"meter", "meters", "m"}},
        {Dim::Length, 1000, 0, "kilometre", "kilometres", {"kilometer", "kilometers", "km", "kms", "k"}},
        {Dim::Length, 0.0254, 0, "inch", "inches", {}},
        {Dim::Length, 0.3048, 0, "foot", "feet", {"ft"}},
        {Dim::Length, 0.9144, 0, "yard", "yards", {"yd", "yds"}},
        {Dim::Length, 1609.344, 0, "mile", "miles", {"mi"}},
        {Dim::Length, 1852, 0, "nautical mile", "nautical miles", {}},
        {Dim::Length, 9.4607304725808e15, 0, "light year", "light years", {"light-year", "light-years"}},
        {Dim::Mass, 1e-6, 0, "milligram", "milligrams", {"mg"}},
        {Dim::Mass, 0.001, 0, "gram", "grams", {"g", "gm", "gms", "gramme", "grammes"}},
        {Dim::Mass, 1, 0, "kilogram", "kilograms", {"kg", "kgs", "kilo", "kilos"}},
        {Dim::Mass, 1000, 0, "tonne", "tonnes", {"metric ton", "metric tons"}},
        {Dim::Mass, 0.028349523125, 0, "ounce", "ounces", {"oz"}},
        {Dim::Mass, 0.45359237, 0, "pound", "pounds", {"lb", "lbs"}},
        {Dim::Mass, 6.35029318, 0, "stone", "stone", {"stones"}},
        {Dim::Volume, 0.001, 0, "millilitre", "millilitres", {"milliliter", "milliliters", "ml", "mls"}},
        {Dim::Volume, 1, 0, "litre", "litres", {"liter", "liters", "l"}},
        {Dim::Volume, 0.00492892159375, 0, "teaspoon", "teaspoons", {"tsp"}},
        {Dim::Volume, 0.01478676478125, 0, "tablespoon", "tablespoons", {"tbsp"}},
        {Dim::Volume, 0.2365882365, 0, "cup", "cups", {}},
        {Dim::Volume, 0.0295735295625, 0, "fluid ounce", "fluid ounces", {"fl oz"}},
        {Dim::Volume, 0.56826125, 0, "pint", "pints", {}},
        {Dim::Volume, 3.785411784, 0, "gallon", "gallons", {"us gallon", "us gallons"}},
        {Dim::Volume, 4.54609, 0, "imperial gallon", "imperial gallons", {"uk gallon", "uk gallons"}},
        {Dim::Volume, 1000, 0, "cubic metre", "cubic metres", {"cubic meter", "cubic meters"}},
        {Dim::Temperature, 1, 273.15, "degree celsius", "degrees celsius",
         {"celsius", "centigrade", "degrees centigrade", "degree centigrade", "degrees c", "c"}},
        {Dim::Temperature, 5.0 / 9.0, 273.15 - 32 * 5.0 / 9.0, "degree fahrenheit", "degrees fahrenheit",
         {"fahrenheit", "degrees f", "f"}},
        {Dim::Temperature, 1, 0, "kelvin", "kelvin", {"kelvins", "degrees kelvin"}},
        {Dim::Speed, 1, 0, "metre per second", "metres per second",
         {"meters per second", "meter per second", "m over s", "mps"}},
        {Dim::Speed, 1000.0 / 3600, 0, "kilometre per hour", "kilometres per hour",
         {"kilometers per hour", "kilometer per hour", "km over h", "km over hr", "kph", "kmh", "k's an hour",
          "kilometres an hour", "kilometers an hour"}},
        {Dim::Speed, 1609.344 / 3600, 0, "mile per hour", "miles per hour", {"mph", "miles an hour"}},
        {Dim::Speed, 1852.0 / 3600, 0, "knot", "knots", {}},
        {Dim::Time, 1, 0, "second", "seconds", {"sec", "secs", "s"}},
        {Dim::Time, 60, 0, "minute", "minutes", {"min", "mins"}},
        {Dim::Time, 3600, 0, "hour", "hours", {"hr", "hrs"}},
        {Dim::Time, 86400, 0, "day", "days", {}},
        {Dim::Time, 604800, 0, "week", "weeks", {}},
        {Dim::Time, 31557600, 0, "year", "years", {}},
        {Dim::Area, 1, 0, "square metre", "square metres", {"square meter", "square meters", "sq m"}},
        {Dim::Area, 0.09290304, 0, "square foot", "square feet", {"sq ft"}},
        {Dim::Area, 10000, 0, "hectare", "hectares", {"ha"}},
        {Dim::Area, 4046.8564224, 0, "acre", "acres", {}},
        {Dim::Data, 1e6, 0, "megabyte", "megabytes", {"mb", "megs"}},
        {Dim::Data, 1e9, 0, "gigabyte", "gigabytes", {"gb", "gigs"}},
        {Dim::Data, 1e12, 0, "terabyte", "terabytes", {"tb"}},
    }};
    return kUnits;
}

const Unit* FindUnit(std::string_view words) {
    if (words.starts_with("a ")) words.remove_prefix(2);
    if (words.starts_with("an ")) words.remove_prefix(3);
    for (const auto& u : Units()) {
        if (words == u.singular || words == u.plural) return &u;
        for (auto a : u.aliases) {
            if (words == a) return &u;
        }
    }
    return nullptr;
}

std::string Join(std::span<const std::string> words) {
    std::string s;
    for (const auto& w : words) s += (s.empty() ? "" : " ") + w;
    return s;
}

/// "5 miles", "a cup", "100 degrees fahrenheit", "half a litre".
std::optional<std::pair<double, const Unit*>> Quantity(std::span<const std::string> words) {
    if (words.empty()) return std::nullopt;
    if (const Unit* u = FindUnit(Join(words))) {  // "a mile", "mile"
        return std::pair{1.0, u};
    }
    std::vector<std::string> t(words.begin(), words.end());
    // "5km", "100f": split a number glued to a unit.
    if (t.size() == 1) {
        std::size_t k = 0;
        while (k < t[0].size() && (std::isdigit(static_cast<unsigned char>(t[0][k])) || t[0][k] == '.' || t[0][k] == '-')) ++k;
        if (k > 0 && k < t[0].size()) t = {t[0].substr(0, k), t[0].substr(k)};
    }
    auto n = ParseNumberAt(t, 0);
    if (!n || n->next >= t.size()) return std::nullopt;
    double v = n->value;
    std::size_t next = n->next;
    if (next < t.size() && t[next] == "thousand") {
        v *= 1000;
        ++next;
    }
    if (next < t.size() && t[next] == "degrees" && next + 1 == t.size()) return std::nullopt;  // ambiguous
    const Unit* u = FindUnit(Join(std::span{t}.subspan(next)));
    if (!u) return std::nullopt;
    return std::pair{v, u};
}

double ToBase(double v, const Unit& u) { return v * u.factor + u.offset; }
double FromBase(double v, const Unit& u) { return (v - u.offset) / u.factor; }

std::string Amount(double v, const Unit& u) {
    const std::string n = SpokenNumberText(v, 6);
    return std::format("{} {}", n, n == "1" ? u.singular : u.plural);
}

}  // namespace

std::string SpokenNumberText(double value, int digits) {
    if (value == 0) return "0";
    const double rounded = std::round(value);
    if (std::abs(value - rounded) <= 1e-9 * std::max(1.0, std::abs(value)) && std::abs(rounded) < 1e15) {
        return std::format("{}", static_cast<long long>(rounded));
    }
    std::string s;
    if (std::abs(value) >= 1e15 || std::abs(value) < 1e-6) {
        s = std::format("{:.{}g}", value, digits);
    } else {
        // Fixed notation with `digits` significant digits.
        const int magnitude = static_cast<int>(std::floor(std::log10(std::abs(value))));
        const int decimals = std::max(0, digits - 1 - magnitude);
        s = std::format("{:.{}f}", value, decimals);
        if (s.find('.') != std::string::npos) {
            while (s.ends_with('0')) s.pop_back();
            if (s.ends_with('.')) s.pop_back();
        }
    }
    return s;
}

std::optional<CalcResult> Calculate(std::string_view request) {
    const std::string n = Prepare(request);
    if (n.empty()) return std::nullopt;
    return Parser{SplitWords(n)}.Run();
}

std::optional<std::string> Convert(std::string_view request) {
    std::string n = Prepare(request);
    static constexpr std::array<std::string_view, 3> kLeadIns{"convert ", "change ", "turn "};
    StripAllPrefixes(n, kLeadIns);
    const auto t = SplitWords(n);
    if (t.size() < 3) return std::nullopt;

    auto answer = [](double v, const Unit& from, const Unit& to) -> std::optional<std::string> {
        if (from.dim != to.dim || &from == &to) return std::nullopt;
        const double out = FromBase(ToBase(v, from), to);
        return std::format("{} is {}.", Amount(v, from), Amount(out, to));
    };

    // "how many feet are in a mile", "how many grams in 3 pounds", "how many ml is a cup"
    if (t[0] == "how" && t[1] == "many") {
        for (std::size_t k = 3; k < t.size(); ++k) {
            if (!OneOf(t[k], {"in", "is", "are", "make", "per"})) continue;
            const Unit* to = FindUnit(Join(std::span{t}.subspan(2, k - 2)));
            if (!to) continue;
            std::size_t from = k + 1;
            while (from < t.size() && OneOf(t[from], {"in", "are", "there"})) ++from;
            if (from >= t.size()) continue;
            auto q = Quantity(std::span{t}.subspan(from));
            if (q) return answer(q->first, *q->second, *to);
        }
        return std::nullopt;
    }

    // "5 miles to kilometres", "100 fahrenheit in celsius", "a cup in ml"
    for (std::size_t k = 1; k + 1 < t.size(); ++k) {
        if (!OneOf(t[k], {"to", "in", "into", "as"})) continue;
        auto q = Quantity(std::span{t}.subspan(0, k));
        if (!q) continue;
        std::size_t to = k + 1;
        if (to < t.size() && t[to] == "how") return std::nullopt;
        if (OneOf(t[to], {"many", "much"})) ++to;  // "5 km in how many miles" -> handled below
        const Unit* target = FindUnit(Join(std::span{t}.subspan(to)));
        if (target) return answer(q->first, *q->second, *target);
    }
    return std::nullopt;
}

std::optional<std::string> CalcSkill::Handle(std::string_view request) {
    if (auto c = Convert(request)) return c;
    auto r = Calculate(request);
    if (!r) return std::nullopt;
    if (!r->ok) return r->error;
    return std::format("That's {}.", SpokenNumberText(r->value));
}

}  // namespace hc
