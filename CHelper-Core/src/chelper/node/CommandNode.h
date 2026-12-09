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

#include <chelper/lexer/TokenReader.h>
#include <chelper/node/NodeWithType.h>
#include <chelper/resources/id/BlockId.h>
#include <chelper/resources/id/ItemId.h>
#include <chelper/resources/id/NormalId.h>
#include <chelper/util/CPackMemory.h>
#include <chelper/util/LifetimeBound.h>
#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <limits>
#include <memory>
#include <memory_resource>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace CHelper {

    class CPack;

    namespace Node {

        class NodeBase {
        public:
            static void *operator new(size_t bytes) {
                return allocateCPackObject(bytes, __STDCPP_DEFAULT_NEW_ALIGNMENT__);
            }

            static void *operator new(size_t bytes, std::align_val_t alignment) {
                return allocateCPackObject(bytes, static_cast<size_t>(alignment));
            }

            static void *operator new(size_t bytes, const std::nothrow_t &) noexcept {
                return allocateCPackObjectNothrow(bytes, __STDCPP_DEFAULT_NEW_ALIGNMENT__);
            }

            static void *operator new(size_t bytes, std::align_val_t alignment, const std::nothrow_t &) noexcept {
                return allocateCPackObjectNothrow(bytes, static_cast<size_t>(alignment));
            }

            static void *operator new(size_t, void *pointer) noexcept { return pointer; }

            static void operator delete(void *pointer) noexcept { deallocateCPackObject(pointer); }
            static void operator delete(void *pointer, std::align_val_t) noexcept { deallocateCPackObject(pointer); }
            static void operator delete(void *pointer, const std::nothrow_t &) noexcept { deallocateCPackObject(pointer); }
            static void operator delete(void *pointer, std::align_val_t, const std::nothrow_t &) noexcept { deallocateCPackObject(pointer); }
            static void operator delete(void *, void *) noexcept {}
        };

        class NodeSerializable : public NodeBase {
        public:
            std::optional<std::pmr::string> id;
            std::optional<std::pmr::u16string> brief;
            std::optional<std::pmr::u16string> description;
            std::optional<bool> isMustAfterSpace;

            NodeSerializable() = default;

            // 输入视图只在构造期间使用，内容立即复制到节点持有的 PMR 字符串。
            NodeSerializable(std::optional<std::string_view> id,
                             std::optional<std::u16string_view> description,
                             bool isMustAfterSpace);

            [[nodiscard]] bool getIsMustAfterSpace() const;
        };

        class NodeWrapped : public NodeBase {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::WRAPPED;
            NodeWithType innerNode;
            //存储下一个节点，需要调用构造函数之后再进行添加
            std::pmr::vector<NodeWrapped *> nextNodes{CPackMemoryRouter::getAllocationResource()};
            bool hasNextLF = false;

            explicit NodeWrapped(NodeWithType innerNode CHELPER_LIFETIME_BOUND);

            void pushNextNode(NodeWrapped *node);

            [[nodiscard]] NodeSerializable &getNodeSerializable() const CHELPER_LIFETIME_BOUND;
        };

        class NodeSingleSymbol;

        class NodeWildcardArgument : public NodeSerializable {
        public:
            using NodeSerializable::NodeSerializable;

            std::optional<std::pmr::u16string> wildcardDescription;
            std::unique_ptr<NodeSingleSymbol> wildcard;
        };

        template<bool isJson>
        class NodeTemplateBoolean : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = isJson ? NodeTypeId::JSON_BOOLEAN : NodeTypeId::BOOLEAN;
            std::optional<std::pmr::u16string> descriptionTrue, descriptionFalse;

            NodeTemplateBoolean() = default;

            NodeTemplateBoolean(const std::optional<std::string> &id,
                                const std::optional<std::u16string> &description,
                                const std::optional<std::u16string> &descriptionTrue,
                                const std::optional<std::u16string> &descriptionFalse)
                : NodeSerializable(id, description, false),
                  descriptionTrue(copyPmrU16StringOptional(descriptionTrue)),
                  descriptionFalse(copyPmrU16StringOptional(descriptionFalse)) {}
        };

        using NodeBoolean = NodeTemplateBoolean<false>;
        using NodeJsonBoolean = NodeTemplateBoolean<true>;

        template<class T, bool isJson>
        class NodeTemplateNumber
            : public std::conditional_t<std::is_same_v<T, int32_t> && !isJson, NodeWildcardArgument, NodeSerializable> {
            using Base = std::conditional_t<std::is_same_v<T, int32_t> && !isJson, NodeWildcardArgument, NodeSerializable>;

        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = isJson ? (std::is_same<T, int32_t>() ? NodeTypeId::JSON_INTEGER : NodeTypeId::JSON_FLOAT)
                                                                        : (std::is_same<T, int32_t>() ? NodeTypeId::INTEGER : NodeTypeId::FLOAT);
            std::optional<T> min, max;

            NodeTemplateNumber() = default;

            NodeTemplateNumber(const std::optional<std::string> &id,
                               const std::optional<std::u16string> &description,
                               const std::optional<T> &min,
                               const std::optional<T> &max)
                : Base(id, description, false),
                  min(min),
                  max(max) {}

            static auto str2number(const char *str, char *&end) {
                if constexpr (std::numeric_limits<T>::is_integer) {
                    return std::strtoimax(str, &end, 10);
                } else if constexpr (std::is_same<T, float>()) {
                    return std::strtof(str, &end);
                } else if constexpr (std::is_same<T, double>()) {
                    return std::strtod(str, &end);
                } else if constexpr (std::is_same<T, long double>()) {
                    return std::strtold(str, &end);
                }
            }

            static auto str2number(const std::string &str, char *&end) {
                return str2number(str.c_str(), end);
            }
        };

        using NodeFloat = NodeTemplateNumber<float, false>;
        using NodeInteger = NodeTemplateNumber<int32_t, false>;
        using NodeJsonFloat = NodeTemplateNumber<float, true>;
        using NodeJsonInteger = NodeTemplateNumber<int32_t, true>;

        class NodeAnd : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::AND;
            std::pmr::vector<NodeWithType> childNodes{CPackMemoryRouter::getAllocationResource()};
            std::pmr::vector<std::pmr::string> childNodeIds{CPackMemoryRouter::getAllocationResource()};

            NodeAnd() = default;

            explicit NodeAnd(std::pmr::vector<NodeWithType> childNodes);

            explicit NodeAnd(std::initializer_list<NodeWithType> childNodes);
        };

        class NodeOr : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::OR;
            std::pmr::vector<NodeWithType> childNodes{CPackMemoryRouter::getAllocationResource()};
            std::pmr::vector<std::pmr::string> childNodeIds{CPackMemoryRouter::getAllocationResource()};
            bool isAttachToEnd = false, isUseFirst = false;
            bool noSuggestion = false;
            // 资源包生成的重复选项可共用一次首词读取。
            bool wordAlternatives = false;
            const char16_t *defaultErrorReason = nullptr;
            ASTNodeId::ASTNodeId nodeId = ASTNodeId::NONE;

            NodeOr() = default;

            NodeOr(std::pmr::vector<NodeWithType> childNodes,
                   bool isAttachToEnd,
                   bool isUseFirst = false,
                   bool noSuggestion = false,
                   const char16_t *defaultErrorReason CHELPER_LIFETIME_BOUND = nullptr,
                   ASTNodeId::ASTNodeId nodeId = ASTNodeId::NONE);

            NodeOr(std::initializer_list<NodeWithType> childNodes,
                   bool isAttachToEnd,
                   bool isUseFirst = false,
                   bool noSuggestion = false,
                   const char16_t *defaultErrorReason CHELPER_LIFETIME_BOUND = nullptr,
                   ASTNodeId::ASTNodeId nodeId = ASTNodeId::NONE);
        };

        class NodeEntry : public NodeBase {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::ENTRY;
            NodeWithType nodeKey;
            NodeWithType nodeSeparator;
            NodeWithType nodeValue;

            NodeEntry() = default;

            NodeEntry(NodeWithType nodeKey CHELPER_LIFETIME_BOUND,
                      NodeWithType nodeSeparator CHELPER_LIFETIME_BOUND,
                      NodeWithType nodeValue CHELPER_LIFETIME_BOUND);
        };

        struct EqualData {
            std::pmr::u16string name{CPackMemoryRouter::getAllocationResource()};
            std::optional<std::pmr::u16string> description;
            bool canUseNotEqual = false;
            //序列化用：值节点在同文件节点表里的id，初始化阶段解析到nodeValue
            std::pmr::string valueNodeId{CPackMemoryRouter::getAllocationResource()};
            NodeWithType nodeValue;

            EqualData() = default;
        };

        class NodeNormalId : public NodeWildcardArgument {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::NORMAL_ID;
            std::optional<std::pmr::string> key;
            std::optional<std::shared_ptr<std::pmr::vector<std::shared_ptr<NormalId>>>> contents;
            std::optional<bool> ignoreError;
            bool allowMissingID = false;
            std::function<ASTNode(const NodeWithType &node, TokenReader &tokenReader)> getNormalIdASTNode;
            std::shared_ptr<std::pmr::vector<std::shared_ptr<NormalId>>> customContents;

            NodeNormalId() = default;

            NodeNormalId(
                    const std::optional<std::string> &id,
                    const std::optional<std::u16string> &description,
                    const std::string &key,
                    bool ignoreError,
                    bool allowMissingID = false,
                    const std::function<ASTNode(const NodeWithType &node, TokenReader &tokenReader)> &getNormalIdASTNode =
                            [](const NodeWithType &node, TokenReader &tokenReader) -> ASTNode {
                        return tokenReader.readStringOrNumberASTNode(node);
                    });

            NodeNormalId(
                    const std::optional<std::string> &id,
                    const std::optional<std::u16string> &description,
                    const std::shared_ptr<std::pmr::vector<std::shared_ptr<NormalId>>> &contents,
                    bool ignoreError,
                    bool allowMissingID = false,
                    const std::function<ASTNode(const NodeWithType &node, TokenReader &tokenReader)> &getNormalIdASTNode =
                            [](const NodeWithType &node, TokenReader &tokenReader) -> ASTNode {
                        return tokenReader.readStringOrNumberASTNode(node);
                    });
        };

        class NodeText : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::TEXT;
            std::shared_ptr<NormalId> data;
            std::function<ASTNode(const NodeWithType &node, TokenReader &tokenReader)> getTextASTNode;

            NodeText() = default;

            NodeText(
                    std::optional<std::string_view> id,
                    std::u16string_view description,
                    const std::shared_ptr<NormalId> &data,
                    const std::function<ASTNode(const NodeWithType &node, TokenReader &tokenReader)> &getTextASTNode =
                            [](const NodeWithType &node, TokenReader &tokenReader) -> ASTNode {
                        return tokenReader.readStringASTNode(node);
                    });
        };

        class NodeEqualEntry : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::EQUAL_ENTRY;
            static NodeText nodeEqual;
            static NodeText nodeNotEqual;
            static NodeOr nodeEqualOrNotEqual;
            std::pmr::vector<EqualData> equalDatas{CPackMemoryRouter::getAllocationResource()};
            std::shared_ptr<std::pmr::vector<std::shared_ptr<NormalId>>> nodeKeyContent;
            NodeNormalId nodeKey;

            NodeEqualEntry() = default;
        };

        class NodeList : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::LIST;
            NodeWithType nodeLeft;
            NodeWithType nodeElement;
            NodeWithType nodeSeparator;
            NodeWithType nodeRight;
            std::pmr::string nodeLeftId{CPackMemoryRouter::getAllocationResource()};
            std::pmr::string nodeElementId{CPackMemoryRouter::getAllocationResource()};
            std::pmr::string nodeSeparatorId{CPackMemoryRouter::getAllocationResource()};
            std::pmr::string nodeRightId{CPackMemoryRouter::getAllocationResource()};
            NodeOr nodeElementOrRight;
            NodeOr nodeSeparatorOrRight;

            NodeList() = default;

            NodeList(NodeWithType nodeLeft CHELPER_LIFETIME_BOUND,
                     NodeWithType nodeElement CHELPER_LIFETIME_BOUND,
                     NodeWithType nodeSeparator CHELPER_LIFETIME_BOUND,
                     NodeWithType nodeRight CHELPER_LIFETIME_BOUND);
        };

        class NodeAny : public NodeBase {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::ANY;
            NodeEntry nodeEntry;
            NodeList nodeObject;
            NodeList nodeList;
            NodeOr nodeAny;

        private:
            NodeAny();

        public:
            static NodeWithType getNodeAny();
        };

        class NodeSingleSymbol : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::SINGLE_SYMBOL;
            char16_t symbol = ' ';
            std::shared_ptr<NormalId> normalId;
            bool isAddSpace = false;

            NodeSingleSymbol() = default;

            NodeSingleSymbol(char16_t symbol,
                             const std::optional<std::u16string> &description,
                             bool isAddSpace = true);
        };

        class NodeOptional : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::OPTIONAL;
            NodeWithType optionalNode;
            std::pmr::string optionalNodeId{CPackMemoryRouter::getAllocationResource()};

            NodeOptional() = default;

            explicit NodeOptional(NodeWithType optionalNode CHELPER_LIFETIME_BOUND);
        };

        class NodeNamespaceId : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::NAMESPACE_ID;
            std::optional<std::pmr::string> key;
            std::optional<std::shared_ptr<std::pmr::vector<std::shared_ptr<NamespaceId>>>> contents;
            std::optional<bool> ignoreError;
            std::shared_ptr<std::pmr::vector<std::shared_ptr<NamespaceId>>> customContents;
            std::shared_ptr<std::pmr::vector<std::shared_ptr<NormalId>>> literalContents;

            NodeNamespaceId() = default;

            NodeNamespaceId(const std::optional<std::string> &id,
                            const std::optional<std::u16string> &description,
                            const std::optional<std::string> &key,
                            bool ignoreError);

            [[nodiscard]] bool containsId(IdMatchCache &matches, XXH64_hash_t hash) const;
        };

        namespace NodeBlockType {
            enum NodeBlockType : uint8_t {
                // <方块ID> [方块状态]
                BLOCK_WITH_BLOCK_STATE = 0,
                // <方块ID>
                BLOCK = 1
            };
        }// namespace NodeBlockType

        class NodeBlock : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::BLOCK;
            static NodeSingleSymbol nodeBlockStateLeftBracket;
            NodeBlockType::NodeBlockType nodeBlockType = NodeBlockType::BLOCK_WITH_BLOCK_STATE;
            std::shared_ptr<BlockIds> blockIds = nullptr;
            NodeNamespaceId nodeBlockId;

            NodeBlock() = default;
        };

        class NodePerCommand : public NodeBase {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::PER_COMMAND;
            std::pmr::vector<std::pmr::u16string> name{CPackMemoryRouter::getAllocationResource()};
            std::optional<std::pmr::u16string> description;
            std::pmr::vector<std::pmr::u16string> syntax{CPackMemoryRouter::getAllocationResource()};
            FreeableNodeWithTypes nodes;
            std::pmr::vector<NodeWrapped> wrappedNodes{CPackMemoryRouter::getAllocationResource()};
            std::pmr::vector<NodeWrapped *> startNodes{CPackMemoryRouter::getAllocationResource()};

            NodePerCommand() = default;
        };

        class NodeCommand : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::COMMAND;
            static NodeSingleSymbol nodeCommandStart;

            std::pmr::vector<NodePerCommand> *commands = nullptr;

            NodeCommand(const std::optional<std::string> &id,
                        const std::optional<std::u16string> &description,
                        std::pmr::vector<NodePerCommand> *commands CHELPER_LIFETIME_BOUND);

            NodeCommand() = default;
        };

        class NodeCommandName : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::COMMAND_NAME;
            std::pmr::vector<NodePerCommand> *commands = nullptr;
        };

        class NodeIntegerWithUnit : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::INTEGER_WITH_UNIT;
            static NodeInteger nodeInteger;
            std::shared_ptr<std::pmr::vector<std::shared_ptr<NormalId>>> units;
            NodeNormalId nodeUnits;
            NodeAnd nodeIntegerWithUnit;
            NodeOr nodeIntegerMaybeHaveUnit;

            NodeIntegerWithUnit() = default;
        };

        namespace NodeItemType {
            enum NodeItemType : uint8_t {
                // <物品ID> <物品数量> <附加值> [物品组件]
                ITEM_GIVE = 0,
                // <物品ID> <附加值> <物品数量>
                ITEM_CLEAR = 1
            };
        }// namespace NodeItemType

        class NodeJson : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::JSON;
            std::pmr::string key{CPackMemoryRouter::getAllocationResource()};
            NodeWithType nodeJson;

            NodeJson(const std::optional<std::string> &id,
                     const std::optional<std::u16string> &description,
                     std::string_view key);

            NodeJson() = default;
        };

        class NodeItem : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::ITEM;
            static NodeInteger nodeCount;
            static NodeInteger nodeAllData;
            NodeItemType::NodeItemType nodeItemType = NodeItemType::ITEM_GIVE;
            NodeNamespaceId nodeItemId;
            std::shared_ptr<std::pmr::vector<std::shared_ptr<ItemId>>> itemIds;
            NodeJson nodeComponent;

            NodeItem() = default;
        };

        class NodeLF : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::LF;

        private:
            NodeLF() = default;

            NodeLF(const std::optional<std::string> &id,
                   const std::optional<std::u16string> &description);

        public:
            static NodeWrapped *getInstance();
        };

        class NodePosition : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::POSITION;
            NodePosition(const std::optional<std::string> &id,
                         const std::optional<std::u16string> &description);

            NodePosition() = default;
        };

        class NodeRange : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::RANGE;
            NodeRange() = default;

            NodeRange(const std::optional<std::string> &id,
                      const std::optional<std::u16string> &description);
        };

        namespace NodeRelativeFloatType {
            enum NodeRelativeFloatType : uint8_t {
                ABSOLUTE_COORDINATE,
                RELATIVE_WORLD_COORDINATE,
                LOCAL_COORDINATE,
            };
        }// namespace NodeRelativeFloatType

        class NodeRelativeFloat : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::RELATIVE_FLOAT;
            static NodeSingleSymbol nodeRelativeNotation;
            static NodeSingleSymbol nodeCaretNotation;
            static NodeOr nodePreSymbol;

            bool canUseCaretNotation = true;

            NodeRelativeFloat() = default;

            NodeRelativeFloat(const std::optional<std::string> &id,
                              const std::optional<std::u16string> &description,
                              bool canUseCaretNotation);
        };

        struct RepeatData {
            std::pmr::string id{CPackMemoryRouter::getAllocationResource()};
            FreeableNodeWithTypes breakNodes;
            std::pmr::vector<FreeableNodeWithTypes> repeatNodes{CPackMemoryRouter::getAllocationResource()};
            std::pmr::vector<bool> isEnd{std::pmr::polymorphic_allocator<bool>{CPackMemoryRouter::getAllocationResource()}};
        };

        class NodeRepeat : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::REPEAT;
            std::pmr::string key{CPackMemoryRouter::getAllocationResource()};
            const RepeatData *repeatData = nullptr;
            NodeWithType nodeElement;

            NodeRepeat() = default;
        };

        class NodeString : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::STRING;
            bool allowMissingString = false;
            bool canContainSpace = false;
            bool ignoreLater = false;

            NodeString() = default;

            NodeString(const std::optional<std::string> &id,
                       const std::optional<std::u16string> &description,
                       bool allowMissingString,
                       bool canContainSpace,
                       bool ignoreLater);
        };

        class NodeTargetSelector : public NodeWildcardArgument {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::TARGET_SELECTOR;
            bool isMustPlayer = false, isMustNPC = false, isOnlyOne = false;
            NodeWithType nodeTargetSelector;

            NodeTargetSelector() = default;
        };

        class NodeJsonElement : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::JSON_ELEMENT;
            FreeableNodeWithTypes nodes;
            std::pmr::string startNodeId{CPackMemoryRouter::getAllocationResource()};
            NodeWithType start;

            NodeJsonElement() = default;

            static NodeWithType getNodeJsonElement();
        };

        class NodeJsonEntry : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::JSON_ENTRY;
            static NodeSingleSymbol nodeSeparator;
            static NodeEntry nodeAllEntry;
            std::pmr::u16string key{CPackMemoryRouter::getAllocationResource()};
            std::pmr::vector<std::pmr::string> value{CPackMemoryRouter::getAllocationResource()};
            NodeText nodeKey;
            NodeOr nodeValue;
            std::optional<NodeEntry> nodeEntry;

            NodeJsonEntry() = default;

            NodeJsonEntry(const std::optional<std::string> &id,
                          const std::optional<std::u16string> &description,
                          std::u16string_view key = std::u16string_view(),
                          std::pmr::vector<std::pmr::string> value = {});

            static NodeWithType getNodeJsonAllEntry();
        };

        class NodeJsonList : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::JSON_LIST;
            static NodeSingleSymbol nodeLeft;
            static NodeSingleSymbol nodeRight;
            static NodeSingleSymbol nodeSeparator;
            static NodeList nodeAllList;
            std::pmr::string data{CPackMemoryRouter::getAllocationResource()};
            std::optional<NodeList> nodeList;

            NodeJsonList() = default;

            NodeJsonList(const std::optional<std::string> &id,
                         const std::optional<std::u16string> &description,
                         std::string_view data = std::string_view());
        };

        class NodeJsonNull : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::JSON_NULL;
            NodeJsonNull() = default;

            NodeJsonNull(const std::optional<std::string> &id,
                         const std::optional<std::u16string> &description);
        };

        class NodeJsonObject : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::JSON_OBJECT;
            static NodeSingleSymbol nodeListLeft;
            static NodeSingleSymbol nodeListRight;
            static NodeSingleSymbol nodeListSeparator;
            std::pmr::vector<NodeJsonEntry> data{CPackMemoryRouter::getAllocationResource()};
            std::optional<NodeOr> nodeElement1;
            NodeOr nodeElement2;
            NodeList nodeList;

            NodeJsonObject() = default;

            NodeJsonObject(const std::optional<std::string> &id,
                           const std::optional<std::u16string> &description);
        };

        class NodeJsonString : public NodeSerializable {
        public:
            static constexpr NodeTypeId::NodeTypeId nodeTypeId = NodeTypeId::JSON_STRING;
            std::optional<FreeableNodeWithTypes> data;
            NodeOr nodeData;

            NodeJsonString() = default;

            NodeJsonString(const std::optional<std::string> &id,
                           const std::optional<std::u16string> &description);
        };

        template<class NodeType>
        NodeWithType::NodeWithType(NodeType &node)
            : nodeTypeId(NodeType::nodeTypeId),
              data(const_cast<NodeBase *>(static_cast<const NodeBase *>(&node))) {
            static_assert(!std::is_same_v<NodeType, NodeWithType>, "NodeWithType is not allowed to be used as NodeType");
            static_assert(!std::is_pointer_v<NodeType>, "NodeType must not be a pointer");
        }

    }// namespace Node

}// namespace CHelper
