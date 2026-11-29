#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace hc {

/// "9 AM", "12:30 PM", "midnight", "noon".
std::string SpokenClockTime(int hour, int minute);

/// 8452.31 -> "8,452.31" (decimals digits after the point; 0 = whole number).
std::string WithCommas(double value, int decimals);

/// {"a"} -> "a"; {"a","b"} -> "a and b"; {"a","b","c"} -> "a, b, and c".
std::string JoinAnd(const std::vector<std::string>& items);

/// Decodes HTML/XML character references: &amp; &lt; &#39; &#x2019; &rsquo; ...
std::string DecodeEntities(std::string_view text);

/// Drops tags, decodes entities and collapses whitespace: "<b>Hi</b>&nbsp;there" -> "Hi there".
std::string PlainText(std::string_view html);

/// Every element named tag in an XML/HTML document, as its inner text
/// (CDATA unwrapped, not decoded): Elements(rss, "title").
std::vector<std::string> Elements(std::string_view doc, std::string_view tag);

/// Lower-case ASCII copy.
std::string Lowered(std::string_view text);

}  // namespace hc
