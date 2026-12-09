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
#include <chelper/linter/Linter.h>
#include <chelper/node/NodeType.h>
#include <chelper/parser/ASTTraversal.h>
#include <chelper/parser/ErrorReasonFactory.h>
#include <chelper/util/IdMatchCache.h>
#include <chelper/util/JsonUtil.h>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utf8.h>
#include <utility>
#include <vector>
#include <xxhash.h>

namespace CHelper::Linter {

    struct QueryState : IdMatchCache {
        struct StringMapping {
            JsonUtil::DecodedStringView decoded;
            size_t offset;

            void apply(ErrorReason &reason) const {
                reason.start = decoded.convert(reason.start) + offset;
                reason.end = decoded.convert(reason.end) + offset;
            }
        };

        struct InnerString {
            ASTTraversal outerTraversal;
            StringMapping mapping;
        };

        const StringMapping *outerMapping = nullptr;
        std::vector<InnerString> innerStrings;

        void add(std::vector<std::shared_ptr<const ErrorReason>> &output, std::shared_ptr<ErrorReason> reason) const {
            for (auto it = innerStrings.rbegin(); it != innerStrings.rend(); ++it) {
                it->mapping.apply(*reason);
            }
            if (outerMapping != nullptr) outerMapping->apply(*reason);
            output.push_back(std::move(reason));
        }
    };

    template<class NodeType>
    struct Linter {};

    template<>
    struct Linter<Node::NodeCommandName> {
        static bool lint(const ASTNode &astNode, std::vector<std::shared_ptr<const ErrorReason>> &errorReasons, QueryState &state) {
            if (astNode.isError()) [[unlikely]] {
                return true;
            }
            const auto &node = *reinterpret_cast<const Node::NodeCommandName *>(astNode.node.data);
            std::u16string_view str = astNode.tokens.string();
            for (const auto &command: *node.commands) {
                for (const auto &name: command.name) {
                    if (str == name) [[unlikely]] {
                        return true;
                    }
                }
            }
            state.add(errorReasons, ErrorReasons::unknownCommandName(ErrorReasonLevel::ID_ERROR, astNode.tokens, str));
            return true;
        }
    };

    template<>
    struct Linter<Node::NodeNamespaceId> {
        static bool lint(const ASTNode &astNode, std::vector<std::shared_ptr<const ErrorReason>> &errorReasons, QueryState &state) {
            if (astNode.isError()) [[unlikely]] {
                return true;
            }
            const auto &node = *reinterpret_cast<const Node::NodeNamespaceId *>(astNode.node.data);
            std::u16string_view str = astNode.tokens.string();
            XXH64_hash_t strHash = XXH3_64bits(str.data(), str.size() * sizeof(decltype(str)::value_type));
            if (!node.containsId(state, strHash)) [[unlikely]] {
                state.add(errorReasons, ErrorReasons::unknownId(ErrorReasonLevel::ID_ERROR, astNode.tokens, str));
            }
            return true;
        }
    };

    template<>
    struct Linter<Node::NodeNormalId> {
        static bool lint(const ASTNode &astNode, std::vector<std::shared_ptr<const ErrorReason>> &errorReasons, QueryState &state) {
            if (astNode.isError()) [[unlikely]] {
                return true;
            }
            const auto &node = *reinterpret_cast<const Node::NodeNormalId *>(astNode.node.data);
            std::u16string_view str = astNode.tokens.string();
            XXH64_hash_t strHash = XXH3_64bits(str.data(), str.size() * sizeof(decltype(str)::value_type));
            if (!state.containsId(node.customContents, strHash)) [[unlikely]] {
                state.add(errorReasons, ErrorReasons::unknownId(ErrorReasonLevel::ID_ERROR, astNode.tokens, str));
            }
            return true;
        }
    };

    template<>
    struct Linter<Node::NodePosition> {
        static bool lint(const ASTNode &astNode, std::vector<std::shared_ptr<const ErrorReason>> &errorReasons, QueryState &state) {
            if (!astNode.isError() && astNode.id == ASTNodeId::NODE_POSITION_POSITIONS_WITH_ERROR) [[unlikely]] {
                state.add(errorReasons, ErrorReasons::mixedCoordinates(ErrorReasonLevel::LOGIC_ERROR, astNode.tokens));
                return true;
            } else {
                return false;
            }
        }
    };

    template<>
    struct Linter<Node::NodeRelativeFloat> {
        static bool lint(const ASTNode &astNode, std::vector<std::shared_ptr<const ErrorReason>> &errorReasons, QueryState &state) {
            if (!astNode.isError() && astNode.id == ASTNodeId::NODE_RELATIVE_FLOAT_WITH_ERROR) [[unlikely]] {
                state.add(errorReasons, ErrorReasons::localCoordinateDisallowed(ErrorReasonLevel::LOGIC_ERROR, astNode.tokens));
                return true;
            } else {
                return false;
            }
        }
    };

    template<>
    struct Linter<Node::NodeEqualEntry> {
        static bool lint(const ASTNode &astNode, std::vector<std::shared_ptr<const ErrorReason>> &errorReasons, QueryState &state) {
            if (astNode.childNodes.size() == 3 && astNode.childNodes[2].node.data == Node::NodeAny::getNodeAny().data) {
                state.add(errorReasons, ErrorReasons::unknownSelectorArgument(ErrorReasonLevel::ID_ERROR, astNode.tokens, astNode.childNodes[0].tokens.string()));
                return true;
            } else {
                return false;
            }
        }
    };

    template<>
    struct Linter<Node::NodeJsonList> {
        static bool lint(const ASTNode &astNode, std::vector<std::shared_ptr<const ErrorReason>> &errorReasons, QueryState &state) {
            if (!astNode.isError() && astNode.id == ASTNodeId::NODE_JSON_ALL_LIST) [[unlikely]] {
                state.add(errorReasons, ErrorReasons::unknownJsonArgument(ErrorReasonLevel::ID_ERROR, astNode.tokens, astNode.tokens.string()));
                return true;
            } else {
                return false;
            }
        }
    };

    template<>
    struct Linter<Node::NodeJsonEntry> {
        static bool lint(const ASTNode &astNode, std::vector<std::shared_ptr<const ErrorReason>> &errorReasons, QueryState &state) {
            if (!reinterpret_cast<Node::NodeJsonEntry *>(astNode.node.data)->nodeEntry.has_value()) [[unlikely]] {
                state.add(errorReasons, ErrorReasons::unknownJsonArgument(ErrorReasonLevel::ID_ERROR, astNode.tokens, astNode.tokens.string()));
                return true;
            } else {
                return false;
            }
        }
    };

    template<class T, bool isJson>
    struct Linter<Node::NodeTemplateNumber<T, isJson>> {
        static bool lint(const ASTNode &astNode, std::vector<std::shared_ptr<const ErrorReason>> &errorReasons, QueryState &state) {
            if (astNode.isError()) [[unlikely]] {
                return true;
            }
            auto &node = *static_cast<const Node::NodeTemplateNumber<T, isJson> *>(astNode.node.data);
            const auto text = astNode.tokens.string();
            std::array<char, 32> buffer;
            std::string utf8;
            const char *str;
            size_t asciiLength = 0;
            if (text.size() < buffer.size()) {
                for (const auto ch: text) {
                    if (ch > 0x7f) break;
                    buffer[asciiLength++] = static_cast<char>(ch);
                }
            }
            if (asciiLength == text.size()) {
                buffer[asciiLength] = '\0';
                str = buffer.data();
            } else {
                utf8 = utf8::utf16to8(text);
                str = utf8.c_str();
            }
            char *end;
            auto value = Node::NodeTemplateNumber<T, isJson>::str2number(str, end);
            if (end == str || *end != '\0' ||
                (std::numeric_limits<T>::has_infinity &&
                 (value == std::numeric_limits<T>::infinity() ||
                  value == -std::numeric_limits<T>::infinity())) ||
                value < node.min.value_or(std::numeric_limits<T>::lowest()) ||
                value > node.max.value_or(std::numeric_limits<T>::max())) [[unlikely]] {
                state.add(errorReasons, ErrorReasons::numberOutOfRange(ErrorReasonLevel::ID_ERROR, astNode.tokens, node.min.value_or(std::numeric_limits<T>::lowest()), node.max.value_or(std::numeric_limits<T>::max()), astNode.tokens.string()));
            }
            return true;
        }
    };

    void lint(const ASTNode &astNode, std::vector<std::shared_ptr<const ErrorReason>> &errorReasons, QueryState &state,
              bool allowDirect = true) {
        ASTTraversal traversal(astNode);
        for (;;) {
            while (const auto *node = traversal.next()) {
                const auto &current = *node;
                const bool isDirty = Node::dispatchNodeType(current.node.nodeTypeId, [&]<class NodeType>() {
                    if constexpr (std::is_same_v<NodeType, Node::NodeJsonString>) {
                        if (current.isAllSpaceError()) return false;
                        if (current.id == ASTNodeId::NODE_STRING_INNER) {
                            QueryState::StringMapping mapping{JsonUtil::DecodedStringView(current.tokens.string()),
                                                              current.tokens.startIndex};
                            if (allowDirect) {
                                state.outerMapping = &mapping;
                                lint(current.childNodes[0], errorReasons, state, false);
                                state.outerMapping = nullptr;
                            } else {
                                state.innerStrings.emplace_back(std::move(traversal), std::move(mapping));
                                traversal = ASTTraversal(current.childNodes[0]);
                            }
                        }
                        return true;
                    } else if constexpr (requires { Linter<NodeType>::lint(current, errorReasons, state); }) {
                        return !current.isAllSpaceError() && Linter<NodeType>::lint(current, errorReasons, state);
                    } else {
                        // 容器、分支和符号等节点没有语义检查。
                        return false;
                    }
                });
                if (isDirty) continue;
                if (current.mode == ASTNodeMode::AND) traversal.visit(current.childNodes);
                if (current.mode == ASTNodeMode::OR) traversal.visit(current.getBestNode());
            }
            if (state.innerStrings.empty()) return;
            traversal = std::move(state.innerStrings.back().outerTraversal);
            state.innerStrings.pop_back();
        }
    }

    std::vector<std::shared_ptr<const ErrorReason>> sortByLevel(std::vector<std::shared_ptr<const ErrorReason>> &&input) {
        if ((input.empty() || input.front()->level <= ErrorReasonLevel::maxLevel) &&
            std::ranges::is_sorted(input, [](const auto &left, const auto &right) {
                return left->level > right->level;
            })) {
            return std::move(input);
        }
        // 从高到低分配每个等级的区间，再按原顺序移入同一等级的错误。
        std::array<size_t, ErrorReasonLevel::ID_ERROR + 1> standardOffsets{};
        std::vector<size_t> extraOffsets;
        const size_t levelCount = static_cast<size_t>(ErrorReasonLevel::maxLevel) + 1;
        std::span<size_t> offsets = standardOffsets;
        if (levelCount > offsets.size()) [[unlikely]] {
            extraOffsets.resize(levelCount);
            offsets = extraOffsets;
        }
        for (const auto &item: input) {
            if (item->level <= ErrorReasonLevel::maxLevel) ++offsets[item->level];
        }
        size_t count = 0;
        for (auto it = offsets.rbegin(); it != offsets.rend(); ++it) {
            count += std::exchange(*it, count);
        }
        std::vector<std::shared_ptr<const ErrorReason>> output(count);
        for (auto &item: input) {
            if (item->level <= ErrorReasonLevel::maxLevel) output[offsets[item->level]++] = std::move(item);
        }
        return output;
    }

    std::vector<std::shared_ptr<const ErrorReason>> getErrorsExceptParseError(const ASTNode &astNode) {
        ErrorReasonMemoryScope errorMemory;
        QueryState state;
        std::vector<std::shared_ptr<const ErrorReason>> result;
        lint(astNode, result, state);
        return sortByLevel(std::move(result));
    }

    std::vector<std::shared_ptr<const ErrorReason>> getErrorReasons(const ASTNode &astNode) {
        ErrorReasonMemoryScope errorMemory;
        QueryState state;
        std::vector<std::shared_ptr<const ErrorReason>> result;
        result.reserve(astNode.errorReasons.size());
        result.insert(result.end(), astNode.errorReasons.begin(), astNode.errorReasons.end());
        lint(astNode, result, state);
        return sortByLevel(std::move(result));
    }

}// namespace CHelper::Linter
