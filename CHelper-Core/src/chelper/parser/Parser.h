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
#include <chelper/resources/CPack.h>
#include <chelper/util/LifetimeBound.h>
#include <string_view>

namespace CHelper::Parser {

    // AST 节点借用语法定义。命令文本由词法结果持有。
    ASTNode parse(std::u16string_view content, Node::NodeWithType mainNode CHELPER_LIFETIME_BOUND);

    ASTNode parse(std::u16string_view content, const CPack &cpack CHELPER_LIFETIME_BOUND);

}// namespace CHelper::Parser
