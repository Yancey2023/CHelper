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

#include <chelper/CHelperCore.h>
#include <chelper/util/LifetimeBound.h>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#ifdef __EMSCRIPTEN__
#include <emscripten/em_macros.h>
#else
#define EMSCRIPTEN_KEEPALIVE
#endif

#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <vector>

namespace CHelper {

    class WebCommandContext {
    public:
        WebCommandContext(const CHelperCore &core, const char16_t *text)
            : parsedCommand(core.createContext(text)) {}

        // 补全结果引用上下文持有的资源，必须在 parsedCommand 之前销毁。
        const std::unique_ptr<const CommandContext> parsedCommand;

        const std::vector<AutoSuggestion::Suggestion> &getSuggestions(size_t cursor) CHELPER_LIFETIME_BOUND {
            if (suggestionCursor != cursor) {
                suggestions = parsedCommand->getSuggestions(cursor);
                suggestionCursor = cursor;
            }
            return suggestions;
        }

    private:
        // 仅保留当前光标对应的一批结果，由单线程 Web 接口使用。
        std::optional<size_t> suggestionCursor;
        std::vector<AutoSuggestion::Suggestion> suggestions;
    };

}// namespace CHelper

namespace {

    using CHelper::WebCommandContext;

    // 用于向JS返回数据的缓冲区，JS侧是单线程的，可以安全复用
    std::vector<std::uint8_t> buffer;

    // ---- 手写内存协议（与 CHelper-Web/src/core/libCHelperWeb.js 一一对应）----
    // 规则：
    //   1. 所有 uint32 字段都位于 4 字节对齐地址
    //   2. UTF-16 字符串按 uint16 连续存储（只需 2 字节对齐）
    //   3. 可变长字符串之后如果还有 uint32 字段，必须补齐到 4 字节对齐
    //   4. buffer 大小计算与真实写入使用完全相同的规则（同一套 align4/offset）
    // 所有布局都基于 "4 字节对齐的起始位置" 计算 offset，u32 写入统一走 writeU32
    // （memcpy，不依赖指针解引用的对齐假设），杜绝未对齐 uint32_t* 解引用。

    // 4 字节向上对齐：C++ 与 JS 必须使用完全相同的公式
    static size_t align4(size_t value) {
        return (value + 3) & ~size_t(3);
    }

    // buffer.data() 与下一个 4 字节对齐地址之间的起始 padding 字节数（0~3）
    static size_t startPadding() {
        size_t address = reinterpret_cast<size_t>(buffer.data());
        return align4(address) - address;
    }

    // 把 buffer 扩容到能容纳 contentSize 字节内容（不含起始 padding），返回起始 padding。
    // 先预留 contentSize + 3 字节把 data() 地址定住，再收缩到实际大小，
    // 保证 prepare 之后 buffer 不会再扩容、data() 地址不再变化。
    // 起始 padding 是协议的一部分，必须真实存在于 buffer 中。
    static size_t prepareBuffer(size_t contentSize) {
        buffer.resize(contentSize + 3);
        size_t padding = startPadding();
        buffer.resize(padding + contentSize);
        return padding;
    }

    // 在 buffer 的 offset 处写入一个 4 字节无符号整数；
    // 调用方保证 (buffer.data() + offset) % 4 == 0
    static size_t writeU32(size_t offset, std::uint32_t value) {
        std::memcpy(buffer.data() + offset, &value, sizeof(value));
        return offset + sizeof(value);
    }

    // 写入 UTF-16 字符串: [u32 长度][u16 数据]，返回数据末尾的位置
    static size_t writeUtf16(size_t offset, const std::u16string_view string) {
        offset = writeU32(offset, static_cast<std::uint32_t>(string.size()));
        if (!string.empty()) {
            std::memcpy(buffer.data() + offset, string.data(), string.size() * sizeof(char16_t));
        }
        return offset + string.size() * sizeof(char16_t);
    }

    // 布局（全部相对 4 字节对齐的起始位置）:
    //   u16字符串     [u32 长度][u16 数据]
    //   错误列表      [u32 数量]([u32 start][u32 end][u32 长度][u16 数据][补齐到4])*
    //   补全列表      [u32 数量]([u32 name长度][u32 description长度][u16 name][u16 description][补齐到4])*
    //   单条补全      [u32 name长度][u32 description长度][u16 name][u16 description]
    //   点击结果      [u32 光标位置][u32 长度][u16 数据]
    //   语法token     [u32 数量][u8 数据]*

    // 布局: [u32 长度][u16 字符串]
    const uint8_t *writeU16String(const std::u16string_view string) {
        size_t offset = prepareBuffer(4 + string.size() * sizeof(char16_t));
        writeUtf16(offset, string);
        return buffer.data();
    }

    // 布局: [u32 数量]([u32 start][u32 end][u32 长度][u16 字符串][补齐到4])*
    const uint8_t *writeErrorReasons(const std::vector<std::shared_ptr<const CHelper::ErrorReason>> &errorReasons) {
        std::vector<std::u16string> messages;
        messages.reserve(errorReasons.size());
        size_t contentSize = sizeof(std::uint32_t);
        for (const auto &item: errorReasons) {
            // 格式化一次，计算长度和实际写入共用文本，协议保持不变。
            messages.push_back(item->getMessage());
            contentSize = align4(contentSize + 12 + messages.back().size() * sizeof(char16_t));
        }
        size_t offset = prepareBuffer(contentSize);
        offset = writeU32(offset, static_cast<std::uint32_t>(errorReasons.size()));
        for (size_t i = 0; i < errorReasons.size(); ++i) {
            offset = writeU32(offset, static_cast<std::uint32_t>(errorReasons[i]->start));
            offset = writeU32(offset, static_cast<std::uint32_t>(errorReasons[i]->end));
            offset = writeUtf16(offset, messages[i]);
            offset = align4(offset);
        }
        return buffer.data();
    }

    // 一条补全建议的内容字节数（不含记录间 padding）
    size_t getSuggestionBytes(const CHelper::AutoSuggestion::Suggestion &suggestion) {
        size_t size = 4 * sizeof(std::uint32_t);
        size += suggestion.content->name.size() * sizeof(char16_t);
        if (const auto *preview = suggestion.content->preview) {
            size += preview->value.size() * sizeof(char16_t);
        }
        if (suggestion.content->description.has_value()) {
            size += suggestion.content->description->size() * sizeof(char16_t);
        }
        return size;
    }

    // 写入预览类型和三条带长度的 UTF-16 字符串；每条补全建议按 4 字节对齐。
    size_t writeSuggestion(size_t offset, const CHelper::AutoSuggestion::Suggestion &suggestion) {
        const auto &content = *suggestion.content;
        const auto description = content.description ? std::u16string_view(*content.description) : std::u16string_view{};
        const auto preview = content.preview ? *content.preview : CHelper::SuggestionPreview{};
        offset = writeU32(offset, static_cast<std::uint32_t>(preview.kind));
        offset = writeU32(offset, static_cast<std::uint32_t>(content.name.size()));
        offset = writeU32(offset, static_cast<std::uint32_t>(description.size()));
        offset = writeU32(offset, static_cast<std::uint32_t>(preview.value.size()));
        for (const std::u16string_view value: {std::u16string_view(content.name), description, preview.value}) {
            if (value.empty()) continue;
            const size_t size = value.size() * sizeof(char16_t);
            std::memcpy(buffer.data() + offset, value.data(), size);
            offset += size;
        }
        return offset;
    }

    // 布局: [u32 数量]([补全建议][补齐到4])*
    const uint8_t *writeSuggestions(const std::vector<CHelper::AutoSuggestion::Suggestion> &suggestions) {
        size_t contentSize = sizeof(std::uint32_t);
        for (const auto &item: suggestions) {
            // 每条记录结束后补齐到 4，保证下一条记录的 u32 字段对齐
            contentSize = align4(contentSize + getSuggestionBytes(item));
        }
        size_t offset = prepareBuffer(contentSize);
        offset = writeU32(offset, static_cast<std::uint32_t>(suggestions.size()));
        for (const auto &item: suggestions) {
            offset = writeSuggestion(offset, item);
            offset = align4(offset);
        }
        return buffer.data();
    }

    // 布局: [u32 光标位置][u32 长度][u16 字符串]
    const uint8_t *writeSuggestionClickResult(const std::pair<std::u16string, size_t> &result) {
        size_t offset = prepareBuffer(8 + result.first.size() * sizeof(char16_t));
        offset = writeU32(offset, static_cast<std::uint32_t>(result.second));
        offset = writeUtf16(offset, result.first);
        return buffer.data();
    }

    // 布局: [u32 数量][u8]*
    const uint8_t *writeSyntaxTokens(const std::vector<CHelper::SyntaxHighlight::SyntaxTokenType::SyntaxTokenType> &tokenTypes) {
        size_t offset = prepareBuffer(4 + tokenTypes.size());
        offset = writeU32(offset, static_cast<std::uint32_t>(tokenTypes.size()));
        if (!tokenTypes.empty()) {
            std::memcpy(buffer.data() + offset, tokenTypes.data(), tokenTypes.size());
        }
        return buffer.data();
    }

}// namespace

extern "C" {

EMSCRIPTEN_KEEPALIVE CHelper::CHelperCore *init(const char *cpackPtr, size_t cpackLength) {
    return CHelper::CHelperCore::createByBinary(std::string_view(cpackPtr, cpackLength));
}

EMSCRIPTEN_KEEPALIVE void release(const CHelper::CHelperCore *core) {
    delete core;
}

EMSCRIPTEN_KEEPALIVE WebCommandContext *createCommandContext(const CHelper::CHelperCore *core, const char16_t *command) {
    if (core == nullptr) [[unlikely]] {
        return nullptr;
    }
    try {
        return new WebCommandContext(*core, command);
    } catch (...) {
        return nullptr;
    }
}

EMSCRIPTEN_KEEPALIVE void releaseCommandContext(WebCommandContext *context) {
    delete context;
}

EMSCRIPTEN_KEEPALIVE const uint8_t *contextGetCommand(const WebCommandContext *context) {
    if (context == nullptr) [[unlikely]] {
        return nullptr;
    }
    return writeU16String(context->parsedCommand->getCommand());
}

EMSCRIPTEN_KEEPALIVE const uint8_t *contextGetStructure(const WebCommandContext *context) {
    if (context == nullptr) [[unlikely]] {
        return nullptr;
    }
    return writeU16String(context->parsedCommand->getStructure());
}

EMSCRIPTEN_KEEPALIVE const uint8_t *contextGetParamHint(const WebCommandContext *context, size_t index) {
    if (context == nullptr) [[unlikely]] {
        return nullptr;
    }
    return writeU16String(context->parsedCommand->getParamHint(index));
}

EMSCRIPTEN_KEEPALIVE const uint8_t *contextGetErrorReasons(const WebCommandContext *context) {
    if (context == nullptr) [[unlikely]] {
        return nullptr;
    }
    return writeErrorReasons(context->parsedCommand->getErrorReasons());
}

EMSCRIPTEN_KEEPALIVE size_t contextGetSuggestionSize(WebCommandContext *context, size_t index) {
    if (context == nullptr) [[unlikely]] {
        return 0;
    }
    return context->getSuggestions(index).size();
}

EMSCRIPTEN_KEEPALIVE const uint8_t *contextGetSuggestion(WebCommandContext *context, size_t index, size_t which) {
    if (context == nullptr) [[unlikely]] {
        return nullptr;
    }
    const auto &suggestions = context->getSuggestions(index);
    if (which >= suggestions.size()) {
        return nullptr;
    }
    // 单条补全建议不带数量前缀，也不需要在末尾补齐（后面没有别的字段）
    size_t offset = prepareBuffer(getSuggestionBytes(suggestions[which]));
    writeSuggestion(offset, suggestions[which]);
    return buffer.data();
}

EMSCRIPTEN_KEEPALIVE const uint8_t *contextGetAllSuggestions(WebCommandContext *context, size_t index) {
    if (context == nullptr) [[unlikely]] {
        return nullptr;
    }
    return writeSuggestions(context->getSuggestions(index));
}

EMSCRIPTEN_KEEPALIVE const uint8_t *contextApplySuggestion(WebCommandContext *context, size_t index, size_t which) {
    if (context == nullptr) [[unlikely]] {
        return nullptr;
    }
    const auto &suggestions = context->getSuggestions(index);
    if (which >= suggestions.size()) [[unlikely]] {
        return nullptr;
    }
    return writeSuggestionClickResult(context->parsedCommand->applySuggestion(suggestions[which]));
}

EMSCRIPTEN_KEEPALIVE const uint8_t *contextGetSyntaxTokens(const WebCommandContext *context) {
    if (context == nullptr) [[unlikely]] {
        return nullptr;
    }
    return writeSyntaxTokens(context->parsedCommand->getSyntaxResult().tokenTypes);
}

EMSCRIPTEN_KEEPALIVE size_t contextGetNodeCount(const WebCommandContext *context) {
    if (context == nullptr) [[unlikely]] {
        return 0;
    }
    return context->parsedCommand->getNodeCount();
}
}
