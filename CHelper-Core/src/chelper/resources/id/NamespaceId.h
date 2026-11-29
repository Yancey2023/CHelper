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

#include <chelper/resources/id/NormalId.h>
#include <chelper/util/CPackMemory.h>
#include <chelper/util/LifetimeBound.h>
#include <memory>
#include <optional>
#include <string>

namespace CHelper {

    class NamespaceId : public NormalId {
    public:
        std::optional<std::pmr::u16string> idNamespace;

    private:
        std::shared_ptr<NormalId> idWithNamespace;

    public:
        std::shared_ptr<NormalId> &getIdWithNamespace() CHELPER_LIFETIME_BOUND;
    };

}// namespace CHelper
