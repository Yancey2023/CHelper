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

#include <chelper/auto_suggestion/Suggestion.h>
#include <chelper/parser/ASTNode.h>
#include <chelper/resources/CPack.h>
#include <chelper/syntax_highlight/SyntaxResult.h>
#include <chelper/util/LifetimeBound.h>
#include <cstddef>
#include <memory>
#include <memory_resource>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace CHelper {

    class CommandContextMemoryResource {
    private:
        // AST 的各项分配一起存活到上下文销毁，无需逐块回收或维护池的空闲链表。
        alignas(std::max_align_t) std::byte buffer[1024];
        MonotonicResource resource;

    public:
        CommandContextMemoryResource()
            : resource(buffer, sizeof(buffer), std::pmr::new_delete_resource()) {
            Node::initializeStaticNodes();
        }

        [[nodiscard]] std::pmr::memory_resource *getResource() noexcept CHELPER_LIFETIME_BOUND {
            return &resource;
        }
#if defined(CHELPER_RESOURCE_AUDIT)
        [[nodiscard]] MonotonicResource::Snapshot snapshot() const noexcept { return resource.snapshot(); }
#endif
    };

    class CommandContextMemoryScope {
    private:
        std::pmr::memory_resource *restore = nullptr;
        size_t depth = 0;
        bool active = false;

    public:
        explicit CommandContextMemoryScope(std::pmr::memory_resource *resource CHELPER_LIFETIME_BOUND)
            : restore(CPackMemoryRouter::getCurrent()), active(true) {
            depth = CPackMemoryRouter::enter(resource);
        }

        void release() noexcept {
            if (active) {
                CPackMemoryRouter::leave(depth, restore);
                active = false;
            }
        }


        ~CommandContextMemoryScope() {
            release();
        }

        CommandContextMemoryScope(const CommandContextMemoryScope &) = delete;
        CommandContextMemoryScope &operator=(const CommandContextMemoryScope &) = delete;
    };

    /**
     * 命令上下文，持有某条命令解析好的AST
     * 与CHelperCore不同，CommandContext不保存光标等可变状态，
     * 所有操作都是只读的，位置信息由调用方通过参数传入
     * 因此：
     * 1. 同一个CommandContext可以被多个线程同时读取
     * 2. 多个CommandContext可以共享同一个CPack并行工作，适合下游多线程场景
     *
     * 必须用shared_ptr持有CPack而不能用裸指针或引用借用：
     * AST节点内部直接持有指向CPack数据的指针（如NodeCommand::commands、
     * NodeRepeat::repeatData），CPack必须活得和引用它的CommandContext一样久。
     * CPack的生命周期由内核和所有上下文共同决定，共享所有权是最直接的表达；
     * const限定保证共享之后不会被任何一方修改，这是多线程并发读取安全的前提
     */
    class CommandContext {
    private:
        std::shared_ptr<const CPack> cpack;
        CommandContextMemoryResource memory;
        CommandContextMemoryScope memoryScope;
        ASTNode astNode;
        const std::u16string_view command;
        const size_t nodeCount;

    public:
        /**
         * 解析命令文本并生成AST
         * @param cpack   共享的资源包
         * @param command 命令文本，构造时复制到词法结果中，不借用调用方的存储
         */
        CommandContext(std::shared_ptr<const CPack> cpack, std::u16string_view command);

        ~CommandContext();

        [[nodiscard]] const CPack &getCPack() const CHELPER_LIFETIME_BOUND { return *cpack; }

#if defined(CHELPER_RESOURCE_AUDIT)
        [[nodiscard]] MonotonicResource::Snapshot getMemorySnapshot() const noexcept {
            return memory.snapshot();
        }
#endif

        /**
         * 获取这个上下文对应的命令文本（借用视图，仅在上下文存活期间有效）
         */
        [[nodiscard]] std::u16string_view getCommand() const CHELPER_LIFETIME_BOUND { return command; }

        /**
         * 获取解析好的 AST（借用视图，仅在上下文存活期间有效）。
         * 发布给查询线程后不得修改其引用的资源节点。
         */
        [[nodiscard]] const ASTNode *getAstNode() const CHELPER_LIFETIME_BOUND { return &astNode; }

        /**
         * 获取命令结构
         */
        [[nodiscard]] std::u16string getStructure() const;

        /**
         * 获取指定位置的参数注释
         * @param index 光标位置
         */
        [[nodiscard]] std::u16string getParamHint(size_t index) const;

        /**
         * 获取指定位置的补全建议；内容直接引用共享资源，不复制文本。
         * 返回结果仅保证在当前 CommandContext 存活期间有效；调用方须保持
         * 上下文存活，且不得修改其共享资源。结果容器及其复制引用必须先于
         * 上下文销毁，shared_ptr 不单独保证底层 PMR 资源的生命周期。
         * @param index 光标位置
         */
        [[nodiscard]] std::vector<AutoSuggestion::Suggestion> getSuggestions(size_t index) const CHELPER_LIFETIME_BOUND;

        /**
         * 获取语法高亮结果；其中 str 借用命令文本，须保持当前上下文存活。
         */
        [[nodiscard]] SyntaxHighlight::SyntaxResult getSyntaxResult() const CHELPER_LIFETIME_BOUND;

        /**
         * 获取只读错误原因；参数独立持有，结果可在上下文销毁后格式化
         */
        [[nodiscard]] std::vector<std::shared_ptr<const ErrorReason>> getErrorReasons() const;

        /**
         * 获取最佳解析路径中已经匹配的命令语义节点数量
         */
        [[nodiscard]] size_t getNodeCount() const { return nodeCount; }

        /**
         * 把指定位置的第which个补全建议应用到命令文本
         * 和CHelperCore::onSuggestionClick不同，这个函数不会修改自身的状态
         * @param index 计算补全建议时的光标位置
         * @param which 第几个补全建议，从0开始
         * @return 应用后的新命令文本和新的光标位置，补全建议不存在时返回std::nullopt
         */
        [[nodiscard]] std::optional<std::pair<std::u16string, size_t>>
        applySuggestion(size_t index, size_t which) const;

        /** 应用从当前上下文取得的补全建议。 */
        [[nodiscard]] std::pair<std::u16string, size_t>
        applySuggestion(const AutoSuggestion::Suggestion &suggestion) const;
    };

    /**
     * 统计最佳解析路径中已经匹配的命令语义节点数量
     * 供CommandContext和CHelperCore共同使用
     */
    [[nodiscard]] size_t countSemanticNodes(const ASTNode &astNode);

}// namespace CHelper
