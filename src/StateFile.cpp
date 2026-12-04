#include "StateFile.hpp"

#include "Config.hpp"

#include <spdlog/spdlog.h>

#include <fstream>

namespace hc {

namespace fs = std::filesystem;

nlohmann::json StateFile::Load() const {
    if (file_.empty()) return nullptr;
    std::ifstream in(file_, std::ios::binary);
    if (!in) return nullptr;
    auto value = nlohmann::json::parse(in, nullptr, false);
    if (value.is_discarded()) {
        spdlog::warn("{} is not valid JSON; starting afresh", file_.string());
        return nullptr;
    }
    return value;
}

void StateFile::Save(const nlohmann::json& value) const {
    if (file_.empty()) return;
    std::error_code ec;
    fs::create_directories(file_.parent_path(), ec);
    fs::path tmp = file_;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out << value.dump(2) << '\n';
        if (!out) {
            spdlog::warn("cannot write {}", tmp.string());
            return;
        }
    }
    fs::rename(tmp, file_, ec);
    if (ec) spdlog::warn("cannot replace {}: {}", file_.string(), ec.message());
}

StateFile StateFileFor(const Config& config, std::string_view name) {
    if (!config.stateDir) return {};
    return StateFile{*config.stateDir / name};
}

}  // namespace hc
