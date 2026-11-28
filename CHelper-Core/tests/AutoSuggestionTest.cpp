/**
 * It is part of CHelper. CHelper is a command helper for Minecraft Bedrock Edition.
 * Copyright (C) 2026  Yancey
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "CpackTestHelper.h"
#include <algorithm>
#include <chelper/CHelperCore.h>
#include <chelper/parser/Parser.h>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utf8.h>
#include <utility>
#include <vector>
#include <xxhash.h>

namespace CHelper::Test {

    constexpr const char *JSON_NULL_NODES = R"([
    {
      "id": "nullnode",
      "start": "N",
      "node": [
        {"type": "JSON_NULL", "id": "N", "description": "null parameter"}
      ]
    }
  ])";

    constexpr const char *JSON_NULL_COMMANDS = R"([
    {
      "name": ["nullcmd"],
      "description": "null test command",
      "syntax": ["/nullcmd <v: json>"],
      "node": {"<v: json>": {"type": "JSON", "key": "nullnode"}}
    }
  ])";

    static std::shared_ptr<CHelperCore> createNullCommandCore() {
        std::unique_ptr<CPack> cpack;
        const bool success = tryCreateCpack(makeCpackJson(JSON_NULL_NODES, "[]", JSON_NULL_COMMANDS), cpack);
        EXPECT_TRUE(success);
        if (!success) {
            return nullptr;
        }
        return std::shared_ptr<CHelperCore>(new CHelperCore(std::shared_ptr<const CPack>(std::move(cpack))));
    }

    static bool hasSuggestionWithContent(const std::vector<AutoSuggestion::Suggestion> &suggestions,
                                         const std::u16string_view name) {
        for (const auto &item: suggestions) {
            if (std::u16string_view(item.content->name) == name) {
                return true;
            }
        }
        return false;
    }

    TEST(AutoSuggestionTest, WildcardDescriptionOptsInPerArgument) {
        const auto json = makeCpackJson("[]", "[]", R"([
            {
                "name": ["allowwildcard"],
                "syntax": ["/allowwildcard <v>"],
                "node": {"<v>": {"type": "INTEGER", "wildcardDescription": "any score"}}
            },
            {
                "name": ["missingwildcard"],
                "syntax": ["/missingwildcard <v>"],
                "node": {"<v>": {"type": "INTEGER"}}
            },
            {
                "name": ["emptywildcard"],
                "syntax": ["/emptywildcard <v>"],
                "node": {"<v>": {"type": "INTEGER", "wildcardDescription": ""}}
            },
            {
                "name": ["nullwildcard"],
                "syntax": ["/nullwildcard <v>"],
                "node": {"<v>": {"type": "INTEGER", "wildcardDescription": null}}
            },
            {
                "name": ["wildcardid"],
                "syntax": ["/wildcardid <v>"],
                "node": {"<v>": {"type": "NORMAL_ID", "contents": [{"name": "recipe"}], "wildcardDescription": "all recipes"}}
            }
        ])");
        std::unique_ptr<CPack> cpack;
        ASSERT_TRUE(tryCreateCpack(json, cpack));
        CHelperCore core(std::shared_ptr<const CPack>(serialization::createCPackByJson(cpack->toJson())));

        const std::u16string input = u"/allowwildcard ";
        const std::unique_ptr<CommandContext> context(core.createContext(input));
        const auto suggestions = context->getSuggestions(input.size());
        const auto wildcard = std::ranges::find_if(suggestions, [](const auto &suggestion) {
            return suggestion.content->name == u"*";
        });
        ASSERT_NE(wildcard, suggestions.end());
        ASSERT_TRUE(wildcard->content->description.has_value());
        EXPECT_EQ(*wildcard->content->description, u"any score");
        EXPECT_EQ(context->applySuggestion(*wildcard).first, u"/allowwildcard *");

        for (const std::u16string_view command: {u"/missingwildcard ", u"/emptywildcard ", u"/nullwildcard "}) {
            const std::unique_ptr<CommandContext> incomplete(core.createContext(command));
            EXPECT_FALSE(hasSuggestionWithContent(incomplete->getSuggestions(command.size()), u"*"));
            const std::unique_ptr<CommandContext> invalid(core.createContext(std::u16string(command) + u"*"));
            EXPECT_FALSE(invalid->getErrorReasons().empty());
        }
        const std::u16string_view idCommand = u"/wildcardid ";
        const std::unique_ptr<CommandContext> idContext(core.createContext(idCommand));
        EXPECT_TRUE(hasSuggestionWithContent(idContext->getSuggestions(idCommand.size()), u"recipe"));
        for (const std::u16string_view command: {u"/allowwildcard 42", u"/allowwildcard *", u"/wildcardid \"*\""}) {
            const std::unique_ptr<CommandContext> parsed(core.createContext(command));
            EXPECT_TRUE(parsed->getErrorReasons().empty()) << utf8::utf16to8(command);
        }
        const std::unique_ptr<CommandContext> quotedInteger(core.createContext(u"/allowwildcard \"*\""));
        EXPECT_FALSE(quotedInteger->getErrorReasons().empty());
    }

    //只有当前输入是"null"的前缀时才应该建议null
    TEST(AutoSuggestionTest, NullLiteralPrefixSuggestion) {
        const auto core = createNullCommandCore();
        ASSERT_NE(core, nullptr);
        struct Case {
            std::u16string command;
            bool expectNull;
        };
        const std::vector<Case> cases = {
                {u"nullcmd ", true},
                {u"nullcmd n", true},
                {u"nullcmd nu", true},
                {u"nullcmd nul", true},
                {u"nullcmd null", true},
                {u"nullcmd x", false},
                {u"nullcmd u", false},
                {u"nullcmd ul", false},
                {u"nullcmd ll", false},
                {u"nullcmd nulx", false},
        };
        for (const auto &item: cases) {
            SCOPED_TRACE(utf8::utf16to8(item.command));
            std::unique_ptr<CommandContext> context(core->createContext(item.command));
            const auto suggestions = context->getSuggestions(item.command.length());
            EXPECT_EQ(hasSuggestionWithContent(suggestions, u"null"), item.expectNull);
        }
    }

    //null建议应该替换整个当前token
    TEST(AutoSuggestionTest, NullSuggestionReplacesToken) {
        const auto core = createNullCommandCore();
        ASSERT_NE(core, nullptr);
        const std::u16string command = u"nullcmd nul";
        std::unique_ptr<CommandContext> context(core->createContext(command));
        const auto suggestions = context->getSuggestions(command.length());
        for (size_t which = 0; which < suggestions.size(); ++which) {
            const auto &item = suggestions[which];
            if (item.content->name != u"null") {
                continue;
            }
            EXPECT_EQ(item.start, 8);
            EXPECT_EQ(item.end, 11);
            //应用建议后应该得到完整的null
            const auto applied = context->applySuggestion(command.length(), which);
            ASSERT_TRUE(applied.has_value());
            EXPECT_EQ(applied->first, u"nullcmd null");
        }
    }

    //命名空间ID的省略minecraft逻辑：显式声明"minecraft"命名空间的条目也应该生成裸名建议。
    //std::size(u"minecraft")包含结尾'\0'导致的长度错误曾使这类条目丢失裸名建议
    constexpr const char *NAMESPACE_EXTRA_IDS = R"({"type": "namespace", "id": "nsid", "content": [
      {"name": "cow", "idNamespace": "minecraft", "description": "cow entity"},
      {"name": "creeper", "description": "creeper entity"}
    ]})";

    constexpr const char *NAMESPACE_COMMANDS = R"([
    {
      "name": ["ns"],
      "description": "namespace test command",
      "syntax": ["/ns <v: id>"],
      "node": {"<v: id>": {"type": "NAMESPACE_ID", "key": "nsid"}}
    }
  ])";

    static std::shared_ptr<CHelperCore> createNamespaceCore() {
        std::unique_ptr<CPack> cpack;
        const bool success = tryCreateCpack(makeCpackJson("[]", "[]", NAMESPACE_COMMANDS, NAMESPACE_EXTRA_IDS), cpack);
        EXPECT_TRUE(success);
        if (!success) {
            return nullptr;
        }
        return std::shared_ptr<CHelperCore>(new CHelperCore(std::shared_ptr<const CPack>(std::move(cpack))));
    }

    TEST(AutoSuggestionTest, ExplicitMinecraftNamespaceOmitted) {
        const auto core = createNamespaceCore();
        ASSERT_NE(core, nullptr);
        {
            //显式"minecraft"命名空间的条目：裸名和完整名都应该被建议
            const std::u16string command = u"ns cow";
            std::unique_ptr<CommandContext> context(core->createContext(command));
            const auto suggestions = context->getSuggestions(command.length());
            EXPECT_TRUE(hasSuggestionWithContent(suggestions, u"cow"));
            EXPECT_TRUE(hasSuggestionWithContent(suggestions, u"minecraft:cow"));
        }
        {
            //未声明命名空间的条目行为不变
            const std::u16string command = u"ns creeper";
            std::unique_ptr<CommandContext> context(core->createContext(command));
            const auto suggestions = context->getSuggestions(command.length());
            EXPECT_TRUE(hasSuggestionWithContent(suggestions, u"creeper"));
            EXPECT_TRUE(hasSuggestionWithContent(suggestions, u"minecraft:creeper"));
        }
    }

    TEST(AutoSuggestionTest, CompactIdHashPreservesMatchingAndDeduplication) {
        const std::vector<std::u16string> names{
                u"", u"stone", u"中文🙂", std::u16string(u"a\0b", 3),
                std::u16string(119, u'长'), std::u16string(120, u'长'), std::u16string(121, u'长'), std::u16string(513, u'长')};
        const std::vector<std::optional<std::u16string>> descriptions{
                std::nullopt, u"", u"说明🙂", std::u16string(u"x\0y", 3), std::u16string(769, u'述')};
        for (const auto &name: names) {
            for (const auto &description: descriptions) {
                const auto id = NormalId::make(name, description);
                const auto nameHash = XXH3_64bits(name.data(), name.size() * sizeof(char16_t));
                EXPECT_TRUE(id->fastMatch(nameHash));
                id->buildHash();
                EXPECT_TRUE(id->fastMatch(nameHash));
                EXPECT_FALSE(id->fastMatch(nameHash ^ 1));
                for (const size_t start: {size_t{0}, size_t{17}, SIZE_MAX}) {
                    const size_t end = start == SIZE_MAX ? start : start + 23;
                    const AutoSuggestion::Suggestion suggestion(start, end, false, id);
                    // 摘要不是外部协议，不固定内部布局；检查匹配与去重所需的语义。
                    const AutoSuggestion::Suggestion duplicate(start, end, false, NormalId::make(name, description));
                    EXPECT_EQ(suggestion.hashCode(), duplicate.hashCode());
                    EXPECT_NE(suggestion.hashCode(), AutoSuggestion::Suggestion(start ^ 1, end, false, id).hashCode());
                    EXPECT_NE(suggestion.hashCode(), AutoSuggestion::Suggestion(start, end ^ 1, false, id).hashCode());
                    EXPECT_NE(suggestion.hashCode(), AutoSuggestion::Suggestion(start, end, true, id).hashCode());
                }
            }
        }
    }
}// namespace CHelper::Test
