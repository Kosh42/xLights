/***************************************************************
 * This source files comes from the xLights project
 * https://www.xlights.org
 * https://github.com/xLightsSequencer/xLights
 * See the github commit history for a record of contributing
 * developers.
 * Copyright claimed based on commit dates recorded in Github
 * License: https://github.com/xLightsSequencer/xLights/blob/master/License.txt
 **************************************************************/

#include "ClaudeCodeService.h"

#include "ClaudeCodeRunner.h"
#include "ai/ServiceManager.h"
#include "ai/ServiceProperty.h"

#include <log.h>

void ClaudeCodeService::SaveSettings() const {
    _sm->setServiceSetting("ClaudeCodeModel", claudeModel);
    for (auto t : GetTypes()) {
        _sm->setServiceSetting(std::string("ClaudeCodeEnable_") + aiType::TypeSettingsSuffix(t), IsEnabledForType(t));
    }
}

void ClaudeCodeService::LoadSettings() {
    claudeModel = _sm->getServiceSetting("ClaudeCodeModel", std::string());
    for (auto t : GetTypes()) {
        SetEnabledForType(t, _sm->getServiceSetting(std::string("ClaudeCodeEnable_") + aiType::TypeSettingsSuffix(t), false));
    }
}

std::vector<ServiceProperty> ClaudeCodeService::GetProperties() const {
    std::vector<ServiceProperty> props;
    props.push_back({ ServiceProperty::Kind::Category, {}, "Claude Code", "Claude Code", {}, {}, {} });
    for (auto t : GetTypes()) {
        props.push_back({ ServiceProperty::Kind::Bool,
                          std::string("ClaudeCode.Enable_") + aiType::TypeSettingsSuffix(t),
                          std::string("Enable ") + aiType::TypeName(t),
                          "Claude Code",
                          "Uses the Claude account the claude program is signed in with on this computer (no API key)",
                          {},
                          IsEnabledForType(t) });
    }
    props.push_back({ ServiceProperty::Kind::String, "ClaudeCode.Model", "Model", "Claude Code",
                      "opus, sonnet, fable or a full model id; empty for Claude Code's default", {}, claudeModel });
    return props;
}

void ClaudeCodeService::SetProperty(const std::string& id, bool value) {
    for (auto t : GetTypes()) {
        if (id == std::string("ClaudeCode.Enable_") + aiType::TypeSettingsSuffix(t)) {
            SetEnabledForType(t, value);
            return;
        }
    }
}

void ClaudeCodeService::SetProperty(const std::string& id, const std::string& value) {
    if (id == "ClaudeCode.Model") {
        claudeModel = value;
    }
}

bool ClaudeCodeService::IsAvailable() const {
    return !_enabledTypes.empty() && MissingCredentials().empty();
}

std::string ClaudeCodeService::MissingCredentials() const {
    if (ClaudeCodeRunner::FindClaudeExecutable().empty()) {
        return "Claude Code isn't installed on this computer: install it from https://claude.com/claude-code and run claude once in a terminal to sign in.";
    }
    return "";
}

std::pair<std::string, bool> ClaudeCodeService::Complete(const std::string& prompt, const std::string& system, int maxTokens) const {
    (void)maxTokens;
    auto r = ClaudeCodeRunner::RunPrompt(prompt, system, claudeModel);
    if (!r.second) {
        spdlog::warn("Claude Code service: {}", r.first);
        return { "Claude Code: " + r.first, false };
    }
    return r;
}
