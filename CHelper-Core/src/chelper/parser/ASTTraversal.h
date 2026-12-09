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

#pragma once

#include <chelper/parser/ASTNode.h>
#include <span>
#include <vector>

namespace CHelper {

    // Keep sibling ranges in visit order, with one range per branching ancestor.
    class ASTTraversal {
        std::span<const ASTNode> current;
        std::span<const ASTNode> outerSiblings;
        std::vector<std::span<const ASTNode>> siblings;

    public:
        explicit ASTTraversal(const ASTNode &root) : current(&root, 1) {}

        [[nodiscard]] const ASTNode *next() {
            if (current.empty()) {
                if (!siblings.empty()) {
                    current = siblings.back();
                    siblings.pop_back();
                } else if (!outerSiblings.empty()) {
                    current = outerSiblings;
                    outerSiblings = {};
                } else {
                    return nullptr;
                }
            }
            const auto *node = &current.front();
            current = current.subspan(1);
            return node;
        }

        void visit(std::span<const ASTNode> children) {
            if (children.empty()) return;
            if (!current.empty()) {
                if (outerSiblings.empty()) {
                    outerSiblings = current;
                } else {
                    siblings.push_back(current);
                }
            }
            current = children;
        }

        void visit(const ASTNode &child) { visit({&child, 1}); }
    };

}// namespace CHelper
