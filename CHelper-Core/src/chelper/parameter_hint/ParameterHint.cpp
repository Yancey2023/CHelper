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

#include <chelper/node/NodeType.h>
#include <chelper/parameter_hint/ParameterHint.h>
#include <chelper/parser/ASTTraversal.h>
#include <cstddef>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>

namespace CHelper::ParameterHint {

    template<class NodeType, class = void>
    struct ParameterHint {
        static std::optional<std::u16string> getHint(const ASTNode &astNode) {
            return std::nullopt;
        }
    };

    template<class NodeType>
    struct ParameterHint<NodeType, std::enable_if_t<std::is_base_of_v<Node::NodeSerializable, NodeType>>> {
        static std::optional<std::u16string> getHint(const ASTNode &astNode) {
            const auto &description = static_cast<const NodeType *>(astNode.node.data)->description;
            if (description.has_value()) {
                return std::u16string(description->data(), description->size());
            }
            return std::nullopt;
        }
    };

    template<>
    struct ParameterHint<Node::NodeBlock> {
        static std::optional<std::u16string> getHint(const ASTNode &astNode) {
            if (astNode.id == ASTNodeId::NODE_BLOCK_BLOCK_ID) {
                return u"方块ID";
            } else if (astNode.id == ASTNodeId::NODE_BLOCK_BLOCK_STATE) {
                return u"方块状态";
            } else {
                return std::nullopt;
            }
        }
    };

    template<>
    struct ParameterHint<Node::NodeCommand> {
        static std::optional<std::u16string> getHint(const ASTNode &astNode) {
            if (astNode.id == ASTNodeId::NODE_COMMAND_COMMAND_NAME) {
                return u"命令的名字";
            } else {
                return std::nullopt;
            }
        }
    };

    template<>
    struct ParameterHint<Node::NodeItem> {
        static std::optional<std::u16string> getHint(const ASTNode &astNode) {
            return std::nullopt;
        }
    };

    template<>
    struct ParameterHint<Node::NodeRepeat> {
        static std::optional<std::u16string> getHint(const ASTNode &astNode) {
            if (astNode.tokens.isEmpty()) [[unlikely]] {
                const auto &description = reinterpret_cast<const Node::NodeRepeat *>(astNode.node.data)->description;
                if (description.has_value()) {
                    return std::u16string(description->data(), description->size());
                }
                return std::nullopt;
            } else {
                return std::nullopt;
            }
        }
    };

    std::optional<std::u16string> getParameterHint(const ASTNode &astNode, size_t index) {
        ASTTraversal traversal(astNode);
        while (const auto *current = traversal.next()) {
            if (index < current->tokens.startIndex || index > current->tokens.endIndex) continue;
            if (!current->isAllSpaceError()) {
                auto hint = Node::dispatchNodeType(current->node.nodeTypeId, [&]<class NodeType>() {
                    return ParameterHint<NodeType>::getHint(*current);
                });
                if (hint.has_value()) return hint;
            }
            if (current->mode == ASTNodeMode::AND) traversal.visit(current->childNodes);
            if (current->mode == ASTNodeMode::OR) traversal.visit(current->getBestNode());
        }
        return std::nullopt;
    }

}// namespace CHelper::ParameterHint
