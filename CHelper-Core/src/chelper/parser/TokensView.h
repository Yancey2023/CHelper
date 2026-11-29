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


#include <chelper/lexer/LexerResult.h>
#include <chelper/lexer/Token.h>
#include <chelper/util/LifetimeBound.h>
#include <concepts>
#include <cstddef>
#include <functional>
#include <memory>
#include <string_view>
#include <type_traits>

namespace CHelper {

    class TokensView {
    public:
        std::shared_ptr<LexerResult> lexerResult;
        size_t start, end;
        size_t startIndex, endIndex;

        TokensView(const std::shared_ptr<LexerResult> &lexerResult, size_t start, size_t end);

        [[nodiscard]] bool isEmpty() const {
            return start >= end;
        }

        [[nodiscard]] bool hasValue() const {
            return start < end;
        }

        const Token &operator[](size_t which) const CHELPER_LIFETIME_BOUND {
            return lexerResult->allTokens[start + which];
        }

        [[nodiscard]] size_t size() const {
            return end - start;
        }

        [[nodiscard]] bool isAllSpace() const;

        template<class Function>
            requires std::invocable<Function &, const Token &>
        void forEach(Function &&function) const {
            for (size_t i = start; i < end; ++i) {
                const Token &token = lexerResult->allTokens[i];
                // MSVC 对 std::invoke 包装的大 lambda 会保留逐 token 调用；
                // 普通回调直接调用，成员指针仍保留 std::invoke 的支持。
                if constexpr (std::is_member_pointer_v<std::remove_cvref_t<Function>>) {
                    std::invoke(function, token);
                } else {
                    function(token);
                }
            }
        }

        [[nodiscard]] std::u16string_view string() const CHELPER_LIFETIME_BOUND {
            return {lexerResult->content.data() + startIndex, endIndex - startIndex};
        }
    };

}// namespace CHelper
