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

#include <algorithm>
#include <array>
#include <chelper/node/NodeType.h>
#include <chelper/parser/ASTTraversal.h>
#include <chelper/syntax_highlight/SyntaxHighlight.h>
#include <chelper/util/JsonUtil.h>
#include <cstddef>
#include <limits>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace CHelper::SyntaxHighlight {

    template<class NodeType>
    struct SyntaxToken {
        static bool collectSyntax(const ASTNode &astNode, SyntaxResultView &syntaxResult) {
            return false;
        }
    };

    template<>
    struct SyntaxToken<Node::NodeJsonNull> {
        static bool collectSyntax(const ASTNode &astNode, SyntaxResultView &syntaxResult) {
            syntaxResult.update(astNode.tokens, SyntaxTokenType::NULL_TOKEN);
            return true;
        }
    };

    template<>
    struct SyntaxToken<Node::NodeJsonString> {
        static bool collectSyntax(const ASTNode &astNode, SyntaxResultView &syntaxResult) {
            syntaxResult.update(astNode.tokens, SyntaxTokenType::STRING);
            return false;
        }
    };

    template<>
    struct SyntaxToken<Node::NodeCommand> {
        static bool collectSyntax(const ASTNode &astNode, SyntaxResultView &syntaxResult) {
            if (astNode.id == ASTNodeId::NODE_COMMAND_COMMAND_NAME) [[likely]] {
                syntaxResult.update(astNode.tokens, SyntaxTokenType::COMMAND);
                return true;
            }
            return false;
        }
    };

    template<>
    struct SyntaxToken<Node::NodeCommandName> {
        static bool collectSyntax(const ASTNode &astNode, SyntaxResultView &syntaxResult) {
            syntaxResult.update(astNode.tokens, SyntaxTokenType::ID);
            return true;
        }
    };

    template<>
    struct SyntaxToken<Node::NodeIntegerWithUnit> {
        static bool collectSyntax(const ASTNode &astNode, SyntaxResultView &syntaxResult) {
            syntaxResult.update(astNode.tokens, SyntaxTokenType::INTEGER);
            return true;
        }
    };

    template<>
    struct SyntaxToken<Node::NodeNamespaceId> {
        static bool collectSyntax(const ASTNode &astNode, SyntaxResultView &syntaxResult) {
            syntaxResult.update(astNode.tokens, SyntaxTokenType::ID);
            return true;
        }
    };

    template<>
    struct SyntaxToken<Node::NodeNormalId> {
        static bool collectSyntax(const ASTNode &astNode, SyntaxResultView &syntaxResult) {
            const auto &node = *reinterpret_cast<const Node::NodeNormalId *>(astNode.node.data);
            if (node.key.has_value()) {
                syntaxResult.update(astNode.tokens, SyntaxTokenType::ID);
            } else if (node.id != "TARGET_SELECTOR_VARIABLE") {
                syntaxResult.update(astNode.tokens, SyntaxTokenType::LITERAL);
            } else {
                syntaxResult.update(astNode.tokens, SyntaxTokenType::TARGET_SELECTOR);
            }
            return true;
        }
    };

    template<>
    struct SyntaxToken<Node::NodePosition> {
        static bool collectSyntax(const ASTNode &astNode, SyntaxResultView &syntaxResult) {
            if (astNode.id == ASTNodeId::NODE_RELATIVE_FLOAT_NUMBER) {
                syntaxResult.update(astNode.tokens, SyntaxTokenType::FLOAT);
                return true;
            } else {
                return false;
            }
        }
    };

    template<>
    struct SyntaxToken<Node::NodeRange> {
        static bool collectSyntax(const ASTNode &astNode, SyntaxResultView &syntaxResult) {
            std::u16string_view str = astNode.tokens.string();
            for (size_t i = 0; i < str.length(); ++i) {
                size_t ch = str[i];
                syntaxResult.update(
                        astNode.tokens.startIndex + i,
                        (ch < '0' || ch > '9') && ch != '-' && ch != '+' ? SyntaxTokenType::RANGE : SyntaxTokenType::INTEGER);
            }
            return true;
        }
    };

    template<>
    struct SyntaxToken<Node::NodeRelativeFloat> {
        static bool collectSyntax(const ASTNode &astNode, SyntaxResultView &syntaxResult) {
            if (astNode.id == ASTNodeId::NODE_RELATIVE_FLOAT_NUMBER) {
                syntaxResult.update(astNode.tokens, SyntaxTokenType::FLOAT);
                return true;
            } else {
                return false;
            }
        }
    };

    template<>
    struct SyntaxToken<Node::NodeString> {
        static bool collectSyntax(const ASTNode &astNode, SyntaxResultView &syntaxResult) {
            syntaxResult.update(astNode.tokens, SyntaxTokenType::STRING);
            return true;
        }
    };

    template<>
    struct SyntaxToken<Node::NodeText> {
        static bool collectSyntax(const ASTNode &astNode, SyntaxResultView &syntaxResult) {
            const auto &node = *reinterpret_cast<const Node::NodeText *>(astNode.node.data);
            if (node.id != "TARGET_SELECTOR_ARGUMENT_EQUAL" && node.id != "TARGET_SELECTOR_ARGUMENT_NOT_EQUAL") {
                syntaxResult.update(astNode.tokens, SyntaxTokenType::LITERAL);
            } else {
                syntaxResult.update(astNode.tokens, SyntaxTokenType::SYMBOL);
            }
            return true;
        }
    };

    template<>
    struct SyntaxToken<Node::NodeSingleSymbol> {
        static bool collectSyntax(const ASTNode &astNode, SyntaxResultView &syntaxResult) {
            syntaxResult.update(astNode.tokens, SyntaxTokenType::SYMBOL);
            return true;
        }
    };

    template<bool isJson>
    struct SyntaxToken<Node::NodeTemplateBoolean<isJson>> {
        static bool collectSyntax(const ASTNode &astNode, SyntaxResultView &syntaxResult) {
            syntaxResult.update(astNode.tokens, SyntaxTokenType::BOOLEAN);
            return true;
        }
    };

    template<class T, bool isJson>
    struct SyntaxToken<Node::NodeTemplateNumber<T, isJson>> {
        static bool collectSyntax(const ASTNode &astNode, SyntaxResultView &syntaxResult) {
            if constexpr (std::numeric_limits<T>::is_integer) {
                syntaxResult.update(astNode.tokens, SyntaxTokenType::INTEGER);
            } else {
                syntaxResult.update(astNode.tokens, SyntaxTokenType::FLOAT);
            }
            return true;
        }
    };

    void colorBrackets(const TokensView &tokens, SyntaxResultView &syntaxResult) {
        std::array<char16_t, 32> brackets;
        std::vector<char16_t> overflow;
        size_t depth = 0;
        tokens.forEach([&](const Token &token) {
            if (token.type != TokenType::SYMBOL || token.content.empty()) [[likely]] {
                return;
            }
            char16_t ch = token.content[0];
            switch (ch) {
                case '[':
                case '{': {
                    switch (depth % 3) {
                        case 0:
                            syntaxResult.update(token.pos, SyntaxTokenType::BRACKET1);
                            break;
                        case 1:
                            syntaxResult.update(token.pos, SyntaxTokenType::BRACKET2);
                            break;
                        case 2:
                            syntaxResult.update(token.pos, SyntaxTokenType::BRACKET3);
                            break;
                        default:
                            std::unreachable();
                    }
                    if (depth < brackets.size()) {
                        brackets[depth] = ch;
                    } else {
                        overflow.push_back(ch);
                    }
                    ++depth;
                } break;
                case ']':
                case '}': {
                    if (depth == 0) break;
                    const char16_t opening = depth <= brackets.size() ? brackets[depth - 1] : overflow.back();
                    if (!((opening == '[' && ch == ']') || (opening == '{' && ch == '}'))) {
                        break;
                    }
                    switch ((depth - 1) % 3) {
                        case 0:
                            syntaxResult.update(token.pos, SyntaxTokenType::BRACKET1);
                            break;
                        case 1:
                            syntaxResult.update(token.pos, SyntaxTokenType::BRACKET2);
                            break;
                        case 2:
                            syntaxResult.update(token.pos, SyntaxTokenType::BRACKET3);
                            break;
                        default:
                            std::unreachable();
                    }
                    if (depth > brackets.size()) overflow.pop_back();
                    --depth;
                } break;
                default:
                    break;
            }
        });
    }

    namespace {

        struct SyntaxQuery {
            const ASTNode *root;
            ASTTraversal traversal;
            SyntaxResultView view;

            SyntaxQuery(const ASTNode &root, SyntaxResultView view) : root(&root), traversal(root), view(view) {}
        };

        struct InnerSyntax {
            SyntaxQuery parent;
            JsonUtil::DecodedStringView decoded;
            size_t offset;
            std::vector<SyntaxTokenType::SyntaxTokenType> colors;
        };

        void enterInnerSyntax(const ASTNode &string, SyntaxQuery &query, std::vector<InnerSyntax> &pending) {
            auto decoded = JsonUtil::DecodedStringView(string.tokens.string());
            const auto offset = string.tokens.startIndex;
            query.view.update(offset, SyntaxTokenType::STRING);
            if (decoded.isComplete) query.view.update(string.tokens.endIndex - 1, SyntaxTokenType::STRING);

            const auto &child = string.childNodes[0];
            const auto text = std::u16string_view(child.tokens.lexerResult->content);
            // 无转义时直接写入父区间；有转义时，子查询结束后再按原坐标回写。
            auto &scope = pending.emplace_back(std::move(query), std::move(decoded), offset,
                                               std::vector<SyntaxTokenType::SyntaxTokenType>{});
            std::span<SyntaxTokenType::SyntaxTokenType> target;
            if (scope.decoded.hasDirectMapping()) {
                target = scope.parent.view.tokenTypes.subspan(offset + 1, scope.decoded.string().size());
                std::ranges::fill(target, SyntaxTokenType::UNKNOWN);
            } else {
                scope.colors.resize(text.size(), SyntaxTokenType::UNKNOWN);
                target = scope.colors;
            }
            query = SyntaxQuery(child, {text, target});
        }

        void resumeOuterSyntax(SyntaxQuery &query, std::vector<InnerSyntax> &pending) {
            auto &scope = pending.back();
            if (!scope.decoded.hasDirectMapping()) {
                const auto length = scope.decoded.string().size();
                size_t start = scope.decoded.convert(0);
                for (size_t i = 0; i < length; ++i) {
                    const size_t end = scope.decoded.convert(i + 1);
                    scope.parent.view.update(scope.offset + start, scope.offset + end, scope.colors[i]);
                    start = end;
                }
            }
            query = std::move(scope.parent);
            pending.pop_back();
        }

        void fillSyntaxResult(const ASTNode &astNode, SyntaxResultView view) {
            SyntaxQuery query(astNode, view);
            std::vector<InnerSyntax> pending;
            for (;;) {
                while (const auto *node = query.traversal.next()) {
                    const auto &current = *node;
                    const bool isDirty = Node::dispatchNodeType(current.node.nodeTypeId, [&]<class NodeType>() {
                        if constexpr (std::is_same_v<NodeType, Node::NodeJsonString>) {
                            if (current.id == ASTNodeId::NODE_STRING_INNER) {
                                enterInnerSyntax(current, query, pending);
                                return true;
                            }
                        }
                        return SyntaxToken<NodeType>::collectSyntax(current, query.view);
                    });
                    if (isDirty) continue;
                    if (current.mode == ASTNodeMode::AND) query.traversal.visit(current.childNodes);
                    if (current.mode == ASTNodeMode::OR) query.traversal.visit(current.getBestNode());
                }
                colorBrackets(query.root->tokens, query.view);
                if (pending.empty()) return;
                resumeOuterSyntax(query, pending);
            }
        }

    }// namespace

    SyntaxResult getSyntaxResult(const ASTNode &astNode) {
        SyntaxResult result(astNode.tokens.lexerResult->content);
        fillSyntaxResult(astNode, result.view());
        return result;
    }

}// namespace CHelper::SyntaxHighlight
