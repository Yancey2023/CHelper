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

#include <chelper/util/LifetimeBound.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace CHelper {

    namespace TokenType {

        enum TokenType : uint8_t {
            STRING,
            NUMBER,
            SYMBOL,
            SPACE,
            LF
        };

        std::u16string getName(TokenType tokenType);
        std::u16string_view getNameView(TokenType tokenType);

    }// namespace TokenType

    class Token {
    public:
        const TokenType::TokenType type;
        const size_t pos;
        const std::u16string_view content;

        Token(TokenType::TokenType type, const size_t &pos, std::u16string_view content CHELPER_LIFETIME_BOUND) noexcept
            : type(type), pos(pos), content(content) {}

        [[nodiscard]] size_t getStartIndex() const {
            return pos;
        }

        [[nodiscard]] size_t getEndIndex() const {
            return pos + content.size();
        }
    };

}// namespace CHelper
