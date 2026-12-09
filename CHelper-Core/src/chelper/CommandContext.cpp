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

#include <chelper/CommandContext.h>
#include <chelper/auto_suggestion/AutoSuggestion.h>
#include <chelper/command_structure/CommandStructure.h>
#include <chelper/linter/Linter.h>
#include <chelper/parameter_hint/ParameterHint.h>
#include <chelper/parser/Parser.h>
#include <chelper/syntax_highlight/SyntaxHighlight.h>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace CHelper {

    namespace {

        bool hasSemanticContent(const ASTNode &astNode) {
            if (astNode.isError()) {
                return false;
            }
            for (size_t i = 0; i < astNode.tokens.size(); ++i) {
                const Token &token = astNode.tokens[i];
                if (token.type != TokenType::SPACE && token.type != TokenType::LF) {
                    return true;
                }
            }
            return false;
        }

    }// namespace

    size_t countSemanticNodes(const ASTNode &astNode) {
        std::vector<const ASTNode *> pending;
        const auto *current = &astNode;
        size_t result = 0;
        for (;;) {
            const auto &children = current->childNodes;
            if (current->node.nodeTypeId == Node::NodeTypeId::WRAPPED) {
                if (!children.empty()) {
                    for (size_t i = children.size(); i > 1; --i) pending.push_back(&children[i - 1]);
                    const auto &inner = children.front();
                    switch (inner.node.nodeTypeId) {
                        case Node::NodeTypeId::COMMAND:
                        case Node::NodeTypeId::REPEAT:
                            current = &inner;
                            continue;
                        case Node::NodeTypeId::LF:
                            break;
                        default:
                            result += hasSemanticContent(inner);
                            break;
                    }
                }
            } else if (current->node.nodeTypeId == Node::NodeTypeId::COMMAND &&
                       current->id == ASTNodeId::NODE_COMMAND_COMMAND_NAME) {
                result += hasSemanticContent(*current);
            } else if (current->node.nodeTypeId != Node::NodeTypeId::COMMAND ||
                       current->id != ASTNodeId::NODE_COMMAND_COMMAND || children.size() >= 2) {
                // 未知命令只有命令名子节点，不计入已匹配节点。
                if (current->mode == ASTNodeMode::OR && current->whichBest < children.size()) {
                    current = &current->getBestNode();
                    continue;
                }
                if (current->mode == ASTNodeMode::AND && !children.empty()) {
                    for (size_t i = children.size(); i > 1; --i) pending.push_back(&children[i - 1]);
                    current = &children.front();
                    continue;
                }
            }
            if (pending.empty()) return result;
            current = pending.back();
            pending.pop_back();
        }
    }

    CommandContext::CommandContext(std::shared_ptr<const CPack> cpack, std::u16string_view command)
        : cpack(std::move(cpack)),
          memory(),
          memoryScope(memory.getResource()),
          astNode(Parser::parse(command, *this->cpack)),
          command(astNode.tokens.lexerResult->content),
          nodeCount(countSemanticNodes(astNode)) {
        memoryScope.release();
    }

    CommandContext::~CommandContext() = default;

    std::u16string CommandContext::getStructure() const {
        return CommandStructure::getStructure(astNode);
    }

    std::u16string CommandContext::getParamHint(size_t index) const {
        return ParameterHint::getParameterHint(astNode, index).value_or(u"未知");
    }

    std::vector<AutoSuggestion::Suggestion> CommandContext::getSuggestions(size_t index) const {
        return AutoSuggestion::getSuggestions(astNode, index).collect();
    }

    SyntaxHighlight::SyntaxResult CommandContext::getSyntaxResult() const {
        return SyntaxHighlight::getSyntaxResult(astNode);
    }

    std::vector<std::shared_ptr<const ErrorReason>> CommandContext::getErrorReasons() const {
        return Linter::getErrorReasons(astNode);
    }

    std::optional<std::pair<std::u16string, size_t>>
    CommandContext::applySuggestion(size_t index, size_t which) const {
        std::vector<AutoSuggestion::Suggestion> suggestions = getSuggestions(index);
        if (which >= suggestions.size()) [[unlikely]] {
            return std::nullopt;
        }
        return applySuggestion(suggestions[which]);
    }

    std::pair<std::u16string, size_t> CommandContext::applySuggestion(const AutoSuggestion::Suggestion &suggestion) const {
        std::u16string_view before = astNode.tokens.string();
        if (suggestion.content->name == u" " && (suggestion.start == 0 || before[suggestion.start - 1] == u' ')) {
            return {std::u16string(before), suggestion.start};
        }
        std::pair<std::u16string, size_t> result;
        result.first.reserve(before.size() - (suggestion.end - suggestion.start) + suggestion.content->name.size() + 1);
        result.first.append(before.substr(0, suggestion.start)).append(suggestion.content->name).append(before.substr(suggestion.end));
        result.second = suggestion.start + suggestion.content->name.length();
        if (suggestion.end != before.length() || !suggestion.isAddSpace) {
            return result;
        }
        // 和CHelperCore::onSuggestionClick一致：在命令末尾补全后重新解析，
        // 决定是否需要额外补一个空格，但不修改当前上下文的状态
        // 临时解析也按整体生命周期分配；只将独立拥有的文本结果返回给调用方。
        CommandContextMemoryResource scratch;
        CommandContextMemoryScope scope(scratch.getResource());
        ASTNode newAstNode = Parser::parse(result.first, *cpack);
        if (newAstNode.isAllSpaceError()) [[likely]] {
            result.first.append(u" ");
            result.second++;
        }
        return result;
    }

}// namespace CHelper
