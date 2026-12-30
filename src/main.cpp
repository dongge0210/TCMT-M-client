#include "main.h"

#include <algorithm>
#include <stdexcept>

#include "core/Config/ConfigManager.h"
#include "core/Utils/Logger.h"

namespace tcmt {
namespace app {

namespace {

enum class CfgType { Bool, Int, Str };

struct CfgKey {
    const char* key;
    CfgType type;
};

constexpr CfgKey kClientConfigKeys[] = {
    {"server.enabled", CfgType::Bool},
    {"server.url", CfgType::Str},
    {"server.insecure", CfgType::Bool},
    {"server.intervalSec", CfgType::Int},
    {"server.enroll", CfgType::Str},
    {"sampling.intervalMs", CfgType::Int},
    {"ui.language", CfgType::Str},
    {"ui.hover", CfgType::Bool},
    {"ui.charts", CfgType::Bool},
    {"ui.temp_na_warn", CfgType::Bool},
    {"ui.animations", CfgType::Bool},
    {"ui.proc_dash_gpu", CfgType::Bool},
    {"ui.proc_dash_context", CfgType::Bool},
    {"ui.proc_dash_io", CfgType::Bool},
    {"ui.proc_dash_net", CfgType::Bool},
    {"ui.proc_detail_io", CfgType::Bool},
    {"ui.proc_detail_net", CfgType::Bool},
};

const CfgKey* FindCfgKey(const std::string& key) {
    for (const auto& k : kClientConfigKeys) {
        if (key == k.key) return &k;
    }
    return nullptr;
}

/// Snapshot keys each section owns. A section the server turns off loses only
/// these keys; keys the table does not know stay.
const std::map<std::string, std::vector<const char*>>& SectionKeys() {
    static const std::map<std::string, std::vector<const char*>> table = {
        {"cpu", {"cpu_usage", "cpu_name"}},
        {"memory", {"memory_used", "memory_total"}},
        {"gpu", {"gpu_usage", "gpu_temp", "gpu_name"}},
        {"thermal", {"cpu_temp", "temperatures", "perCore", "fans"}},
        {"motion", {"ax", "ay", "az", "gx", "gy", "gz", "lidAngle", "hb", "imut"}},
        {"storage", {"disks"}},
        {"network", {"net"}},
        {"power", {"battery"}},
    };
    return table;
}

}  // namespace

int ClampSampleIntervalMs(int ms) {
    return std::max(kSampleIntervalMinMs, std::min(kSampleIntervalMaxMs, ms));
}

std::string JsonSafe(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        if (c == '"' || c == '\\') c = '_';
    }
    return out;
}

void PushedConfig::SetCollect(const std::map<std::string, bool>& collect) {
    std::lock_guard<std::mutex> lk(mutex_);
    collect_ = collect;
}

void PushedConfig::SetIntervalSec(int sec) {
    if (sec >= 1) intervalSec_.store(sec);
}

int PushedConfig::TakeIntervalSec() {
    return intervalSec_.exchange(0);
}

std::string PushedConfig::ApplySectionFilter(std::string body) const {
    std::vector<std::string> off;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        for (const auto& entry : collect_) {
            if (!entry.second) off.push_back(entry.first);
        }
    }
    if (off.empty()) return body;
    try {
        nlohmann::json j = nlohmann::json::parse(body);
        for (const auto& section : off) {
            const auto keys = SectionKeys().find(section);
            if (keys == SectionKeys().end()) continue;
            for (const char* key : keys->second) j.erase(key);
        }
        return j.dump();
    } catch (...) {
        return body;  // an untrimmed sample beats a dropped one
    }
}

std::string BuildConfigSnapshotJson(const ConfigManager& cfg, int sampleIntervalMs) {
    nlohmann::json j;
    j["server.enabled"] = cfg.GetBool("server.enabled", false);
    j["server.url"] = cfg.GetString("server.url", "");
    j["server.insecure"] = cfg.GetBool("server.insecure", false);
    j["server.intervalSec"] = cfg.GetInt("server.intervalSec", 2);
    j["sampling.intervalMs"] = sampleIntervalMs;
    j["ui.language"] = cfg.GetString("ui.language", "en");
    j["ui.hover"] = cfg.GetBool("ui.hover", true);
    j["ui.charts"] = cfg.GetBool("ui.charts", true);
    j["ui.temp_na_warn"] = cfg.GetBool("ui.temp_na_warn", true);
    j["ui.animations"] = cfg.GetBool("ui.animations", false);
    j["ui.proc_dash_gpu"] = cfg.GetBool("ui.proc_dash_gpu", true);
    j["ui.proc_dash_context"] = cfg.GetBool("ui.proc_dash_context", true);
    j["ui.proc_dash_io"] = cfg.GetBool("ui.proc_dash_io", true);
    j["ui.proc_dash_net"] = cfg.GetBool("ui.proc_dash_net", true);
    j["ui.proc_detail_io"] = cfg.GetBool("ui.proc_detail_io", true);
    j["ui.proc_detail_net"] = cfg.GetBool("ui.proc_detail_net", true);
    return j.dump();
}

ConfigSetResult ApplyClientConfigSet(const std::string& payload, ConfigManager& cfg) {
    ConfigSetResult result;
    nlohmann::json in;
    try {
        in = nlohmann::json::parse(payload);
    } catch (const std::exception& e) {
        Logger::Warn(std::string("IPC: ConfigSet is not valid JSON, ignored: ") + e.what());
        return result;
    }
    if (!in.is_object()) {
        Logger::Warn("IPC: ConfigSet is not a JSON object, ignored");
        return result;
    }
    result.valid = true;

    for (auto it = in.begin(); it != in.end(); ++it) {
        const CfgKey* k = FindCfgKey(it.key());
        if (!k) {
            Logger::Warn("IPC: ConfigSet unknown key, ignored: " + it.key());
            continue;
        }
        try {
            switch (k->type) {
                case CfgType::Bool:
                    if (!it.value().is_boolean()) throw std::runtime_error("need boolean");
                    cfg.SetBool(k->key, it.value().get<bool>());
                    break;
                case CfgType::Int:
                    if (!it.value().is_number_integer()) throw std::runtime_error("need integer");
                    cfg.SetInt(k->key, it.value().get<int>());
                    break;
                case CfgType::Str:
                    if (!it.value().is_string()) throw std::runtime_error("need string");
                    cfg.SetString(k->key, it.value().get<std::string>());
                    break;
            }
            result.applied++;
        } catch (const std::exception& e) {
            Logger::Warn(std::string("IPC: ConfigSet type mismatch for ") + k->key + " (" +
                         e.what() + "), ignored");
        }
    }
    result.enrollProvided = in.contains("server.enroll");
    if (result.applied > 0) cfg.Save();
    return result;
}

}  // namespace app
}  // namespace tcmt
