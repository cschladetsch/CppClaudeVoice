#pragma once

#include "ModelPicker.hpp"
#include "Skill.hpp"

#include <memory>

namespace hc {

/// Switching models by voice: "switch the model to dolphin", "use the
/// qwen abliterated model", "switch the image model to juggernaut", "use
/// the adult persona", "what model are you using", "list the models".
class ModelSkill final : public ISkill {
public:
    explicit ModelSkill(std::shared_ptr<ModelPicker> models) : models_(std::move(models)) {}
    std::string_view Name() const override { return "model"; }
    std::optional<std::string> Handle(std::string_view request) override;

private:
    std::shared_ptr<ModelPicker> models_;
};

/// How a model name is read out: "huihui_ai/qwen3-abliterated:8b" -> "qwen3 abliterated 8b".
std::string SpokenModelName(std::string_view name);

}  // namespace hc
