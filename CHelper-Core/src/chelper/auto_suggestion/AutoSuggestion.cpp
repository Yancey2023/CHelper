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
#include <chelper/auto_suggestion/AutoSuggestion.h>
#include <chelper/node/NodeType.h>
#include <chelper/parser/ASTTraversal.h>
#include <chelper/util/CPackMemory.h>
#include <chelper/util/JsonUtil.h>
#include <chelper/util/KMPMatcher.h>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace CHelper::AutoSuggestion {

    static std::shared_ptr<NormalId> spaceId = NormalId::make(u" ", u"空格");
    static std::shared_ptr<NormalId> doubleQuoteMask = NormalId::make(u"\"", u"双引号");
    static std::shared_ptr<NormalId> rangeSymbol = NormalId::make(u"..", u"范围");

    template<class NodeType>
    struct AutoSuggestion {
        static bool collectSuggestions(const ASTNode &astNode, size_t index, Suggestions &suggestions) {
            return false;
        }
    };

    template<>
    struct AutoSuggestion<Node::NodeWildcardArgument> {
        static void addSymbolSuggestion(const ASTNode &astNode, size_t index, Suggestions &suggestions) {
            const auto &node = *static_cast<const Node::NodeWildcardArgument *>(astNode.node.data);
            if (node.wildcard && astNode.tokens.isEmpty()) {
                suggestions.addSymbolSuggestion({index, index, node.wildcard->isAddSpace, node.wildcard->normalId});
            }
        }

        static bool collectSuggestions(const ASTNode &astNode, size_t index, Suggestions &suggestions) {
            addSymbolSuggestion(astNode, index, suggestions);
            return false;
        }
    };

    template<>
    struct AutoSuggestion<Node::NodeInteger> : AutoSuggestion<Node::NodeWildcardArgument> {};

    template<>
    struct AutoSuggestion<Node::NodeTargetSelector> : AutoSuggestion<Node::NodeWildcardArgument> {};

    template<>
    struct AutoSuggestion<Node::NodeBlock> {
        static bool collectSuggestions(const ASTNode &astNode, size_t index, Suggestions &suggestions) {
            if (astNode.id == ASTNodeId::NODE_BLOCK_BLOCK_AND_BLOCK_STATE && !astNode.isError() &&
                astNode.childNodes.size() == 1 && index == astNode.tokens.endIndex) [[likely]] {
                suggestions.addSymbolSuggestion({index, index, false, Node::NodeBlock::nodeBlockStateLeftBracket.normalId});
            }
            return false;
        }
    };

    template<bool isJson>
    struct AutoSuggestion<Node::NodeTemplateBoolean<isJson>> {
        static bool collectSuggestions(const ASTNode &astNode, size_t index, Suggestions &suggestions) {
            const auto &node = *static_cast<const Node::NodeTemplateBoolean<isJson> *>(astNode.node.data);
            KMPMatcher kmpMatcher(astNode.tokens.string().substr(0, index - astNode.tokens.startIndex));
            if (kmpMatcher.match(u"true") != std::u16string::npos) [[unlikely]] {
                suggestions.addLiteralSuggestion({astNode.tokens, true,
                                                  NormalId::make(u"true", node.descriptionTrue)});
            }
            if (kmpMatcher.match(u"false") != std::u16string::npos) [[unlikely]] {
                suggestions.addLiteralSuggestion({astNode.tokens, true,
                                                  NormalId::make(u"false", node.descriptionFalse)});
            }
            return true;
        }
    };

    template<>
    struct AutoSuggestion<Node::NodeCommand> {
        static bool collectSuggestions(const ASTNode &astNode, size_t index, Suggestions &suggestions) {
            const auto &node = *reinterpret_cast<const Node::NodeCommand *>(astNode.node.data);
            if (astNode.id != ASTNodeId::NODE_COMMAND_COMMAND_NAME) [[unlikely]] {
                return false;
            }
            if (index == 0 && astNode.tokens.isEmpty()) [[likely]] {
                suggestions.addSymbolSuggestion({0, 0, false, Node::NodeCommand::nodeCommandStart.normalId});
            }
            std::u16string_view str = astNode.tokens.string().substr(0, index - astNode.tokens.startIndex);
            KMPMatcher kmpMatcher(str);
            std::vector<std::shared_ptr<NormalId>> nameStartOf, nameContain, descriptionContain;
            for (const auto &item: *node.commands) {
                //通过名字进行搜索
                bool flag = false;
                for (const auto &item2: item.name) {
                    size_t index1 = kmpMatcher.match(item2);
                    if (index1 != std::u16string::npos) [[unlikely]] {
                        if (index1 == 0) [[unlikely]] {
                            nameStartOf.push_back(NormalId::make(item2, item.description));
                        } else {
                            nameContain.push_back(NormalId::make(item2, item.description));
                        }
                        flag = true;
                    }
                }
                if (flag) [[unlikely]] {
                    continue;
                }
                //通过介绍进行搜索
                if (item.description.has_value() &&
                    kmpMatcher.match(item.description.value()) != std::u16string::npos) [[unlikely]] {
                    for (const auto &item2: item.name) {
                        descriptionContain.push_back(NormalId::make(item2, item.description));
                    }
                }
            }
            auto compare = [](const auto &item1, const auto &item2) {
                return item1->name < item2->name;
            };
            std::ranges::sort(nameStartOf, compare);
            std::ranges::sort(nameContain, compare);
            std::ranges::sort(descriptionContain, compare);
            size_t start = astNode.tokens.startIndex;
            size_t end = astNode.tokens.endIndex;
            suggestions.reserveIdSuggestion(nameStartOf.size() + nameContain.size() + descriptionContain.size());
            for (const auto &item: nameStartOf) {
                suggestions.addIdSuggestion({start, end, true, item});
            }
            for (const auto &item: nameContain) {
                suggestions.addIdSuggestion({start, end, true, item});
            }
            for (const auto &item: descriptionContain) {
                suggestions.addIdSuggestion({start, end, true, item});
            }
            return true;
        }
    };

    template<>
    struct AutoSuggestion<Node::NodeCommandName> {
        static bool collectSuggestions(const ASTNode &astNode, size_t index, Suggestions &suggestions) {
            const auto &node = *reinterpret_cast<const Node::NodeCommandName *>(astNode.node.data);
            std::u16string_view str = astNode.tokens.string().substr(0, index - astNode.tokens.startIndex);
            KMPMatcher kmpMatcher(str);
            std::vector<std::shared_ptr<NormalId>> nameStartOf, nameContain, descriptionContain;
            for (const auto &item: *node.commands) {
                bool flag = false;
                for (const auto &item2: item.name) {
                    //通过名字进行搜索
                    size_t index1 = kmpMatcher.match(item2);
                    if (index1 != std::u16string::npos) [[unlikely]] {
                        if (index1 == 0) [[unlikely]] {
                            nameStartOf.push_back(NormalId::make(item2, item.description));
                        } else {
                            nameContain.push_back(NormalId::make(item2, item.description));
                        }
                        flag = true;
                    }
                }
                if (flag) [[unlikely]] {
                    continue;
                }
                //通过介绍进行搜索
                if (item.description.has_value() && kmpMatcher.match(item.description.value()) != std::u16string::npos) [[unlikely]] {
                    for (const auto &item2: item.name) {
                        descriptionContain.push_back(NormalId::make(item2, item.description));
                    }
                }
            }
            auto compare = [](const auto &item1, const auto &item2) {
                return item1->name < item2->name;
            };
            std::ranges::sort(nameStartOf, compare);
            std::ranges::sort(nameContain, compare);
            std::ranges::sort(descriptionContain, compare);
            size_t start = astNode.tokens.startIndex;
            size_t end = astNode.tokens.endIndex;
            suggestions.reserveIdSuggestion(nameStartOf.size() + nameContain.size() + descriptionContain.size());
            for (const auto &item: nameStartOf) {
                suggestions.addIdSuggestion({start, end, true, item});
            }
            for (const auto &item: nameContain) {
                suggestions.addIdSuggestion({start, end, true, item});
            }
            for (const auto &item: descriptionContain) {
                suggestions.addIdSuggestion({start, end, true, item});
            }
            return true;
        }
    };

    template<>
    struct AutoSuggestion<Node::NodeNamespaceId> {
        static bool collectSuggestions(const ASTNode &astNode, size_t index, Suggestions &suggestions) {
            const auto &node = *reinterpret_cast<const Node::NodeNamespaceId *>(astNode.node.data);
            const auto prefix = astNode.tokens.string().substr(0, index - astNode.tokens.startIndex);
            const size_t start = astNode.tokens.startIndex;
            const size_t end = astNode.tokens.endIndex;
            const bool addSpace = node.getIsMustAfterSpace();
            constexpr std::u16string_view defaultNamespace = u"minecraft";
            if (prefix.empty()) {
                const auto literalCount = node.literalContents ? node.literalContents->size() : 0;
                suggestions.reserveIdSuggestion(literalCount + 2 * node.customContents->size());
                if (node.literalContents) {
                    for (const auto &item: *node.literalContents) suggestions.addIdSuggestion({start, end, addSpace, item});
                }
                for (const auto &item: *node.customContents) {
                    if (!item->idNamespace || *item->idNamespace == defaultNamespace) {
                        suggestions.addIdSuggestion({start, end, addSpace, item});
                    }
                }
                for (const auto &item: *node.customContents) {
                    suggestions.addIdSuggestion({start, end, addSpace, item->getIdWithNamespace()});
                }
                return true;
            }
            KMPMatcher kmpMatcher(prefix);
            std::vector<std::shared_ptr<NormalId>> nameStartOf, nameContain;
            std::vector<std::shared_ptr<NormalId>> namespaceStartOf, namespaceContain;
            std::vector<std::shared_ptr<NamespaceId>> descriptionContain;
            if (node.literalContents) {
                for (const auto &item: *node.literalContents) {
                    const auto match = kmpMatcher.match(item->name);
                    if (match == 0) {
                        nameStartOf.push_back(item);
                    } else if (match != std::u16string::npos ||
                               (item->description && kmpMatcher.match(*item->description) != std::u16string::npos)) {
                        nameContain.push_back(item);
                    }
                }
            }
            for (const auto &item: *node.customContents) {
                //通过名字进行搜索
                size_t index1 = kmpMatcher.match(item->getIdWithNamespace()->name);
                if (index1 != std::u16string::npos) [[unlikely]] {
                    if (index1 == 0) [[unlikely]] {
                        namespaceStartOf.push_back(item->getIdWithNamespace());
                    } else {
                        namespaceContain.push_back(item->getIdWithNamespace());
                    }
                    //省略minecraft命名空间
                    //注意std::size(u"minecraft")包含结尾的'\0'，长度必须从字符串视图获取；
                    //先比较size再比较内容，Debug下比直接比较更快
                    constexpr std::u16string_view defaultNamespacePrefix = u"minecraft:";
                    if (!item->idNamespace.has_value() ||
                        (item->idNamespace.value().size() == defaultNamespace.size() && item->idNamespace.value() == defaultNamespace)) [[likely]] {
                        if (index1 == defaultNamespacePrefix.size()) [[unlikely]] {
                            nameStartOf.push_back(item);
                        } else if (index1 > defaultNamespacePrefix.size()) [[unlikely]] {
                            nameContain.push_back(item);
                        } else {
                            size_t index2 = kmpMatcher.match(item->name);
                            if (index2 == 0) [[unlikely]] {
                                nameStartOf.push_back(item);
                            } else if (index2 != std::u16string::npos) [[unlikely]] {
                                nameContain.push_back(item);
                            }
                        }
                    }
                    continue;
                }
                //通过介绍进行搜索
                if (item->description.has_value() && kmpMatcher.match(item->description.value()) != std::u16string::npos) [[unlikely]] {
                    descriptionContain.push_back(item);
                }
            }
            suggestions.reserveIdSuggestion(nameStartOf.size() + nameContain.size() +
                                            namespaceStartOf.size() + namespaceContain.size() +
                                            2 * descriptionContain.size());
            for (const auto &item: nameStartOf) {
                suggestions.addIdSuggestion({start, end, node.getIsMustAfterSpace(), item});
            }
            for (const auto &item: nameContain) {
                suggestions.addIdSuggestion({start, end, node.getIsMustAfterSpace(), item});
            }
            for (const auto &item: namespaceStartOf) {
                suggestions.addIdSuggestion({start, end, node.getIsMustAfterSpace(), item});
            }
            for (const auto &item: namespaceContain) {
                suggestions.addIdSuggestion({start, end, node.getIsMustAfterSpace(), item});
            }
            for (const auto &item: descriptionContain) {
                suggestions.addIdSuggestion({start, end, node.getIsMustAfterSpace(), item});
            }
            for (const auto &item: descriptionContain) {
                suggestions.addIdSuggestion({start, end, node.getIsMustAfterSpace(), item->getIdWithNamespace()});
            }
            return true;
        }
    };

    template<>
    struct AutoSuggestion<Node::NodeNormalId> : AutoSuggestion<Node::NodeWildcardArgument> {
        static bool collectSuggestions(const ASTNode &astNode, size_t index, Suggestions &suggestions) {
            addSymbolSuggestion(astNode, index, suggestions);
            const auto &node = *reinterpret_cast<const Node::NodeNormalId *>(astNode.node.data);
            const auto prefix = astNode.tokens.string().substr(0, index - astNode.tokens.startIndex);
            const size_t start = astNode.tokens.startIndex;
            const size_t end = astNode.tokens.endIndex;
            if (prefix.empty()) {
                suggestions.reserveIdSuggestion(node.customContents->size());
                for (const auto &item: *node.customContents) {
                    suggestions.addIdSuggestion({start, end, node.getIsMustAfterSpace(), item});
                }
                return true;
            }
            KMPMatcher kmpMatcher(prefix);
            std::vector<std::shared_ptr<NormalId>> nameStartOf, nameContain, descriptionContain;
            for (const auto &item: *node.customContents) {
                //通过名字进行搜索
                size_t index1 = kmpMatcher.match(item->name);
                if (index1 != std::u16string::npos) [[unlikely]] {
                    if (index1 == 0) [[unlikely]] {
                        nameStartOf.push_back(item);
                    } else {
                        nameContain.push_back(item);
                    }
                    continue;
                }
                //通过介绍进行搜索
                if (item->description.has_value() && kmpMatcher.match(item->description.value()) != std::u16string::npos) [[unlikely]] {
                    descriptionContain.push_back(item);
                }
            }
            suggestions.reserveIdSuggestion(nameStartOf.size() + nameContain.size() + descriptionContain.size());
            for (const auto &item: nameStartOf) {
                suggestions.addIdSuggestion({start, end, node.getIsMustAfterSpace(), item});
            }
            for (const auto &item: nameContain) {
                suggestions.addIdSuggestion({start, end, node.getIsMustAfterSpace(), item});
            }
            for (const auto &item: descriptionContain) {
                suggestions.addIdSuggestion({start, end, node.getIsMustAfterSpace(), item});
            }
            return true;
        }
    };

    bool collectNodeRelativeFloatSuggestions(size_t index, Suggestions &suggestions, bool canUseCaretNotation) {
        suggestions.addSpaceSuggestion({index, index, false, spaceId});
        suggestions.addSymbolSuggestion({index, index, false, Node::NodeRelativeFloat::nodeRelativeNotation.normalId});
        if (canUseCaretNotation) [[likely]] {
            suggestions.addSymbolSuggestion({index, index, false, Node::NodeRelativeFloat::nodeCaretNotation.normalId});
        }
        return true;
    }

    template<>
    struct AutoSuggestion<Node::NodePosition> {
        static bool collectSuggestions(const ASTNode &astNode, size_t index, Suggestions &suggestions) {
            if (astNode.id != ASTNodeId::NODE_POSITION_POSITIONS) [[likely]] {
                return false;
            }
            size_t errorCount = 0;
            for (const auto &item: astNode.childNodes) {
                if (item.isError()) {
                    errorCount++;
                }
            }
            if (errorCount > 0) {
                return collectNodeRelativeFloatSuggestions(index, suggestions, true);
            }
            return true;
        }
    };

    template<>
    struct AutoSuggestion<Node::NodeRelativeFloat> {
        static bool collectSuggestions(const ASTNode &astNode, size_t index, Suggestions &suggestions) {
            const auto &node = *reinterpret_cast<const Node::NodeRelativeFloat *>(astNode.node.data);
            std::u16string_view str = astNode.tokens.string();
            size_t startIndex = astNode.tokens.startIndex;
            for (size_t i = 0; i < str.length(); ++i) {
                if (startIndex + i == index) [[unlikely]] {
                    return collectNodeRelativeFloatSuggestions(index, suggestions, node.canUseCaretNotation);
                }
                if (str[i] != ' ') {
                    return true;
                }
            }
            if (startIndex + str.length() == index) [[unlikely]] {
                return collectNodeRelativeFloatSuggestions(index, suggestions, node.canUseCaretNotation);
            }
            return true;
        }
    };

    template<>
    struct AutoSuggestion<Node::NodeString> {
        static bool collectSuggestions(const ASTNode &astNode, size_t index, Suggestions &suggestions) {
            const auto &node = *reinterpret_cast<const Node::NodeString *>(astNode.node.data);
            if (node.ignoreLater || !node.canContainSpace) [[unlikely]] {
                return true;
            }
            std::u16string_view str = astNode.tokens.string().substr(0, index - astNode.tokens.startIndex);
            if (str.empty()) [[unlikely]] {
                suggestions.addSymbolSuggestion({index, index, false, doubleQuoteMask});
                return true;
            }
            if (str[0] != '"') [[likely]] {
                return true;
            }
            auto convertResult = JsonUtil::DecodedStringView(str);
            if (!convertResult.isComplete) [[likely]] {
                suggestions.addSymbolSuggestion({index, index, false, doubleQuoteMask});
            }
            return true;
        }
    };

    template<>
    struct AutoSuggestion<Node::NodeText> {
        static bool collectSuggestions(const ASTNode &astNode, size_t index, Suggestions &suggestions) {
            const auto &node = *reinterpret_cast<const Node::NodeText *>(astNode.node.data);
            std::u16string_view str = astNode.tokens.string().substr(0, index - astNode.tokens.startIndex);
            //通过名字进行搜索
            size_t index1 = node.data->name.find(str);
            if (index1 != std::u16string::npos) [[likely]] {
                suggestions.addLiteralSuggestion({astNode.tokens, node.getIsMustAfterSpace(), node.data});
                return true;
            }
            //通过介绍进行搜索
            if (node.data->description.has_value()) [[likely]] {
                size_t index2 = node.data->description.value().find(str);
                if (index2 != std::u16string::npos) [[likely]] {
                    suggestions.addLiteralSuggestion({astNode.tokens, node.getIsMustAfterSpace(), node.data});
                }
            }
            return true;
        }
    };

    template<>
    struct AutoSuggestion<Node::NodeRange> {
        static bool collectSuggestions(const ASTNode &astNode, size_t index, Suggestions &suggestions) {
            std::u16string_view str = astNode.tokens.string();
            size_t index0 = str.find(u"..");
            if (index0 != std::u16string::npos) [[unlikely]] {
                index0 += astNode.tokens.startIndex;
                if (index < index0 || index > index0 + 2) [[likely]] {
                    return true;
                }
                suggestions.addSymbolSuggestion({index0, index0 + 2, false, rangeSymbol});
                return true;
            }
            size_t index1 = str.find('.');
            if (index1 != std::u16string::npos) [[unlikely]] {
                index1 += astNode.tokens.startIndex;
                if (index < index1 || index > index1 + 1) [[likely]] {
                    return true;
                }
                suggestions.addSymbolSuggestion({index1, index1 + 1, false, rangeSymbol});
                return true;
            }
            suggestions.addSymbolSuggestion({index, index, false, rangeSymbol});
            return true;
        }
    };

    template<>
    struct AutoSuggestion<Node::NodeJsonList> {
        static bool collectSuggestions(const ASTNode &astNode, size_t index, Suggestions &suggestions) {
            return astNode.id == ASTNodeId::NODE_JSON_ALL_LIST;
        }
    };

    template<>
    struct AutoSuggestion<Node::NodeJsonNull> {
        static bool collectSuggestions(const ASTNode &astNode, size_t index, Suggestions &suggestions) {
            std::u16string_view str = astNode.tokens.string().substr(0, index - astNode.tokens.startIndex);
            //只有当前输入是null的前缀时才建议null，输入u、ul等非前缀内容时不建议
            constexpr std::u16string_view nullLiteral = u"null";
            if (str.size() <= nullLiteral.size() && nullLiteral.substr(0, str.size()) == str) [[likely]] {
                suggestions.addLiteralSuggestion({astNode.tokens, false, NormalId::make(u"null", u"null参数")});
            }
            return true;
        }
    };

    template<>
    struct AutoSuggestion<Node::NodeOr> {
        static bool collectSuggestions(const ASTNode &astNode, size_t index, Suggestions &suggestions) {
            const auto &node = *reinterpret_cast<const Node::NodeOr *>(astNode.node.data);
            return node.noSuggestion;
        }
    };

    template<>
    struct AutoSuggestion<Node::NodeSingleSymbol> {
        static bool collectSuggestions(const ASTNode &astNode, size_t index, Suggestions &suggestions) {
            const auto &node = *reinterpret_cast<const Node::NodeSingleSymbol *>(astNode.node.data);
            if (astNode.tokens.startIndex == index) [[unlikely]] {
                suggestions.addSymbolSuggestion({index, index, node.isAddSpace, node.normalId});
            }
            return true;
        }
    };

    bool canAddSpace(const ASTNode &astNode, size_t index) {
        ASTTraversal traversal(astNode);
        while (const auto *current = traversal.next()) {
            if (std::ranges::any_of(current->errorReasons, [index](const auto &item) {
                    return item->level == ErrorReasonLevel::REQUIRE_SPACE && item->start >= index && item->end <= index;
                })) {
                return true;
            }
            if (current->mode == ASTNodeMode::AND && !current->childNodes.empty()) {
                traversal.visit(current->childNodes.back());
            }
            if (current->mode == ASTNodeMode::OR) traversal.visit(current->childNodes);
        }
        return false;
    }

    namespace {

        struct SuggestionQuery {
            ASTTraversal traversal;
            size_t index;
            Suggestions suggestions;

            SuggestionQuery(const ASTNode &root, size_t index) : traversal(root), index(index) {
                suggestSpace(root);
            }

            // 调用前已把父查询移入续帧。
            void enter(const ASTNode &root, size_t cursor) {
                traversal = ASTTraversal(root);
                index = cursor;
                suggestions = Suggestions();
                suggestSpace(root);
            }

        private:
            void suggestSpace(const ASTNode &root) {
                if (canAddSpace(root, index)) [[unlikely]] {
                    const auto length = root.tokens.string().size();
                    suggestions.addSpaceSuggestion({length, length, false, spaceId});
                }
            }
        };

        struct InnerSuggestion {
            SuggestionQuery parent;
            const ASTNode *wrapper;
            std::optional<JsonUtil::DecodedStringView> decoded;
        };

        Suggestions suggestionsFor(const ASTNode &astNode, size_t index, bool allowDirect);

        void mergeJsonSuggestions(SuggestionQuery &parent, const ASTNode &node,
                                  const JsonUtil::DecodedStringView &decoded, Suggestions &child);

        void enterJsonSuggestions(const ASTNode &node, SuggestionQuery &query, std::vector<InnerSuggestion> &pending,
                                  bool allowDirect) {
            const size_t index = query.index;
            if (node.tokens.isEmpty()) [[unlikely]] {
                query.suggestions.addSymbolSuggestion({index, index, false, doubleQuoteMask});
                return;
            }
            const auto text = node.tokens.string();
            auto decoded = JsonUtil::DecodedStringView(text);
            if (node.id == ASTNodeId::NODE_STRING_INNER) [[unlikely]] {
                const auto prefix = JsonUtil::DecodedStringView(text.substr(0, index - node.tokens.startIndex));
                if (prefix.errorReason == nullptr) {
                    if (allowDirect) {
                        auto child = suggestionsFor(node.childNodes[0], prefix.string().size(), false);
                        mergeJsonSuggestions(query, node, decoded, child);
                    } else {
                        pending.emplace_back(std::move(query), &node, std::move(decoded));
                        query.enter(node.childNodes[0], prefix.string().size());
                    }
                    return;
                }
            }
            if (decoded.errorReason == nullptr && !decoded.isComplete) [[likely]] {
                query.suggestions.addSymbolSuggestion({index, index, false, doubleQuoteMask});
            }
        }

        void mergeJsonSuggestions(SuggestionQuery &parent, const ASTNode &node,
                                  const JsonUtil::DecodedStringView &decoded, Suggestions &child) {
            parent.suggestions.combine(child, [&](Suggestion &suggestion) {
                auto escaped = JsonUtil::string2jsonString(suggestion.content->name);
                suggestion.start = decoded.convert(suggestion.start) + node.tokens.startIndex;
                suggestion.end = decoded.convert(suggestion.end) + node.tokens.startIndex;
                if (escaped.size() != node.tokens.string().size()) [[unlikely]] {
                    auto content = NormalId::make(escaped, suggestion.content->description);
                    content->preview = suggestion.content->preview;
                    suggestion.content = std::move(content);
                }
                return true;
            });
            if (node.hasChildNode() && !node.childNodes[0].isError() &&
                decoded.errorReason == nullptr && !decoded.isComplete) [[likely]] {
                parent.suggestions.addSymbolSuggestion({parent.index, parent.index, false, doubleQuoteMask});
            }
        }

        void mergeOptionalSuggestions(SuggestionQuery &parent, size_t childIndex, Suggestions &child) {
            const size_t index = parent.index;
            parent.suggestions.combine(child, [index, childIndex](Suggestion &suggestion) {
                if (suggestion.start != childIndex || suggestion.end != childIndex) return false;
                suggestion.start = index;
                suggestion.end = index;
                return true;
            });
        }

        bool enterOptionalSuggestions(const ASTNode &node, SuggestionQuery &query, std::vector<InnerSuggestion> &pending,
                                      bool allowDirect) {
            if (node.mode != ASTNodeMode::OR || node.tokens.startIndex != query.index) return false;
            // 先合并偏移后的补全，再按原顺序访问 OPTIONAL 的分支。
            query.traversal.visit(node.childNodes);
            const auto &child = node.childNodes[1];
            if (allowDirect) {
                auto suggestions = suggestionsFor(child, child.tokens.startIndex, false);
                mergeOptionalSuggestions(query, child.tokens.startIndex, suggestions);
            } else {
                pending.emplace_back(std::move(query), &node, std::nullopt);
                query.enter(child, child.tokens.startIndex);
            }
            return true;
        }

        Suggestions suggestionsFor(const ASTNode &astNode, size_t index, bool allowDirect) {
            SuggestionQuery query(astNode, index);
            std::vector<InnerSuggestion> pending;
            for (;;) {
                while (const auto *current = query.traversal.next()) {
                    if (query.index < current->tokens.startIndex || query.index > current->tokens.endIndex) continue;
                    if (!current->isAllSpaceError()) {
                        const bool isDirty = Node::dispatchNodeType(current->node.nodeTypeId, [&]<class NodeType>() {
                            if constexpr (std::is_same_v<NodeType, Node::NodeJsonString>) {
                                enterJsonSuggestions(*current, query, pending, allowDirect);
                                return true;
                            } else if constexpr (std::is_same_v<NodeType, Node::NodeOptional>) {
                                return enterOptionalSuggestions(*current, query, pending, allowDirect);
                            } else {
                                return AutoSuggestion<NodeType>::collectSuggestions(*current, query.index, query.suggestions);
                            }
                        });
                        if (isDirty) continue;
                    }
                    if (current->mode != ASTNodeMode::NONE) query.traversal.visit(current->childNodes);
                }
                if (pending.empty()) return std::move(query.suggestions);

                auto &scope = pending.back();
                if (scope.decoded.has_value()) {
                    mergeJsonSuggestions(scope.parent, *scope.wrapper, *scope.decoded, query.suggestions);
                } else {
                    mergeOptionalSuggestions(scope.parent, scope.wrapper->childNodes[1].tokens.startIndex, query.suggestions);
                }
                query = std::move(scope.parent);
                pending.pop_back();
            }
        }

    }// namespace

    Suggestions getSuggestions(const ASTNode &astNode, size_t index) {
        // 查询可能发生在另一次解析或加载的内存作用域内，新补全文本可以离开该作用域。
        const DefaultCPackMemoryScope memoryScope;
        return suggestionsFor(astNode, index, true);
    }

}// namespace CHelper::AutoSuggestion
