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

#include <array>
#include <chelper/node/NodeType.h>
#include <chelper/parameter_hint/ParameterHint.h>
#include <chelper/parser/ASTTraversal.h>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace CHelper::ParameterHint {

    constexpr auto hasDescription = [] {
        std::array<bool, Node::NodeTypeId::NodeTypeIdCount> result{};
        Node::forEachNodeType([&]<class NodeType>() {
            result[NodeType::nodeTypeId] = std::is_base_of_v<Node::NodeSerializable, NodeType>;
        });
        return result;
    }();

    std::optional<std::u16string_view> getHint(const ASTNode &astNode) {
        const auto id = astNode.node.nodeTypeId;
        switch (id) {
            case Node::NodeTypeId::BLOCK:
                if (astNode.id == ASTNodeId::NODE_BLOCK_BLOCK_ID) return u"方块ID";
                if (astNode.id == ASTNodeId::NODE_BLOCK_BLOCK_STATE) return u"方块状态";
                return std::nullopt;
            case Node::NodeTypeId::COMMAND:
                if (astNode.id == ASTNodeId::NODE_COMMAND_COMMAND_NAME) return u"命令的名字";
                return std::nullopt;
            case Node::NodeTypeId::ITEM:
                return std::nullopt;
            case Node::NodeTypeId::REPEAT:
                if (!astNode.tokens.isEmpty()) return std::nullopt;
                break;
            default:
                break;
        }
        if (id >= hasDescription.size()) [[unlikely]] {
#if CHelperDebug
            throw std::runtime_error("invalid nodeTypeId");
#else
            std::unreachable();
#endif
        }
        if (hasDescription[id]) {
            const auto &description = static_cast<const Node::NodeSerializable *>(astNode.node.data)->description;
            if (description) return std::u16string_view(*description);
        }
        return std::nullopt;
    }

    std::optional<std::u16string> getParameterHint(const ASTNode &astNode, size_t index) {
        ASTTraversal traversal(astNode);
        while (const auto *current = traversal.next()) {
            if (index < current->tokens.startIndex || index > current->tokens.endIndex) continue;
            if (!current->isAllSpaceError()) {
                if (const auto hint = getHint(*current)) return std::u16string(*hint);
            }
            if (current->mode == ASTNodeMode::AND) traversal.visit(current->childNodes);
            if (current->mode == ASTNodeMode::OR) traversal.visit(current->getBestNode());
        }
        return std::nullopt;
    }

}// namespace CHelper::ParameterHint
