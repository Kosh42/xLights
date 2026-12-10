#pragma once

/***************************************************************
 * This source files comes from the xLights project
 * https://www.xlights.org
 * https://github.com/xLightsSequencer/xLights
 * See the github commit history for a record of contributing
 * developers.
 * Copyright claimed based on commit dates recorded in Github
 * License: https://github.com/xLightsSequencer/xLights/blob/master/License.txt
 **************************************************************/

// The Claude AI service (palettes, import mapping, prompts) reached through
// the Claude Code program instead of an API key, so it uses the Claude
// account Claude Code is signed in with on this computer. Desktop only: it
// starts a child process.

#include "ai/claude.h"

class ClaudeCodeService : public claude {
public:
    explicit ClaudeCodeService(ServiceManager* sm) :
        claude(sm) {
        claudeModel.clear(); // Claude Code's own default
    }

    void SaveSettings() const override;
    void LoadSettings() override;
    [[nodiscard]] std::vector<ServiceProperty> GetProperties() const override;
    void SetProperty(const std::string& id, bool value) override;
    void SetProperty(const std::string& id, const std::string& value) override;
    [[nodiscard]] bool IsAvailable() const override;
    [[nodiscard]] std::string GetLLMName() const override {
        return "Claude Code";
    }

protected:
    [[nodiscard]] std::pair<std::string, bool> Complete(const std::string& prompt, const std::string& system, int maxTokens) const override;
    [[nodiscard]] std::string MissingCredentials() const override;
};
