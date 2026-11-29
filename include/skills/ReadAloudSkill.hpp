#pragma once

#include "Desktop.hpp"
#include "Skill.hpp"

#include <memory>
#include <string>
#include <string_view>

namespace hc {

/// "read this" reads the text selected in the window in front; "read this
/// page" fetches the page open in the browser and reads its article text.
/// "Computer, stop" interrupts as usual.
class ReadAloudSkill final : public ISkill {
public:
    ReadAloudSkill(std::shared_ptr<Desktop> desktop, FetchFn fetch, std::size_t limit = 6000)
        : desktop_(std::move(desktop)), fetch_(std::move(fetch)), limit_(limit) {}
    std::string_view Name() const override { return "read"; }
    std::optional<std::string> Handle(std::string_view request) override;

    /// The readable text of a web page: its title, then the paragraphs and
    /// headings of its article (or main part), without menus and scripts.
    static std::string ArticleText(std::string_view html);

private:
    std::string Limited(std::string text) const;
    std::shared_ptr<Desktop> desktop_;
    FetchFn fetch_;
    std::size_t limit_;
};

}  // namespace hc
