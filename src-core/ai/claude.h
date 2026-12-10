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

#include "aiBase.h"
#include "aiType.h"

#include <list>
#include <map>
#include <string>
#include <utility>
#include <vector>

// https://docs.anthropic.com/en/docs/about-claude/models
// https://docs.anthropic.com/en/api/messages

class claude : public aiBase {

    std::string base_url = "https://api.anthropic.com/v1";
    std::string api_key;

protected:
    std::string claudeModel = "claude-sonnet-4-6";

    // Sends one user message (with an optional system prompt) and returns
    // Claude's reply text, or the error and false. The API key service posts
    // to the Messages API; a subclass can reach Claude another way (the
    // desktop's Claude Code service runs the `claude` program) and keep the
    // prompts and reply parsing below.
    [[nodiscard]] virtual std::pair<std::string, bool> Complete(const std::string& prompt, const std::string& system, int maxTokens) const;
    // "" when Complete can be called; else why not.
    [[nodiscard]] virtual std::string MissingCredentials() const;

public:
    explicit claude(ServiceManager* sm) :
        aiBase(sm) {
    }
    ~claude() override = default;

    void SaveSettings() const override;
    void LoadSettings() override;

    [[nodiscard]] std::vector<ServiceProperty> GetProperties() const override;
    void SetProperty(const std::string& id, bool value) override;
    void SetProperty(const std::string& id, const std::string& value) override;

    [[nodiscard]] std::pair<std::string, bool> CallLLM(const std::string& prompt) const override;
    [[nodiscard]] bool IsAvailable() const override;
    [[nodiscard]] std::string GetLLMName() const override {
        return "Claude";
    }
    [[nodiscard]] std::list<aiType::TYPE> GetTypes() const override {
        return std::list({ aiType::TYPE::PROMPT, aiType::TYPE::COLORPALETTES, aiType::TYPE::MAPPING });
    }

    [[nodiscard]] AIColorPalette GenerateColorPalette(const std::string& prompt) const override;
    [[nodiscard]] AIModelMappingResult GenerateModelMapping(
        const std::vector<MappingModelInfo>& sourceModels,
        const std::vector<MappingModelInfo>& targetModels,
        const std::map<std::string, std::string>& existingMappings) const override;
};
