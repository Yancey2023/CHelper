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
#include <string>
#include <string_view>

namespace CHelper::CommandStructure {

    class StructureBuilder {
    private:
        std::u16string &output;

    public:
        explicit StructureBuilder(std::u16string &output CHELPER_LIFETIME_BOUND)
            : output(output) {}

        StructureBuilder &appendUnknown(bool isMustHave) CHELPER_LIFETIME_BOUND {
            return appendStringWithBracket(isMustHave, u"未知");
        }

        StructureBuilder &appendSymbol(char16_t ch) CHELPER_LIFETIME_BOUND {
            output.push_back(ch);
            return *this;
        }

        StructureBuilder &appendString(std::u16string_view str) CHELPER_LIFETIME_BOUND {
            output.append(str);
            return *this;
        }

        StructureBuilder &appendSpace() CHELPER_LIFETIME_BOUND {
            if (output.empty()) return *this;
            return appendSymbol(u' ');
        }

        StructureBuilder &appendLeftBracket(bool isMustHave) CHELPER_LIFETIME_BOUND {
            return appendSymbol(isMustHave ? u'<' : u'[');
        }

        StructureBuilder &appendRightBracket(bool isMustHave) CHELPER_LIFETIME_BOUND {
            return appendSymbol(isMustHave ? u'>' : u']');
        }

        StructureBuilder &appendStringWithBracket(bool isMustHave, std::u16string_view str) CHELPER_LIFETIME_BOUND {
            return appendSpace().appendLeftBracket(isMustHave).appendString(str).appendRightBracket(isMustHave);
        }
    };

}// namespace CHelper::CommandStructure
