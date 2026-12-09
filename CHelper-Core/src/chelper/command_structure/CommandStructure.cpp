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

#include <algorithm>
#include <chelper/command_structure/CommandStructure.h>
#include <chelper/command_structure/StructureBuilder.h>
#include <chelper/node/NodeType.h>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace CHelper::CommandStructure {

    template<class Builder>
    class StructureWork {
        struct Entry {
            const ASTNode *astNode;
            Node::NodeWithType node;
            bool isMustHave;
            bool appendUnknown;
            bool ellipsis = false;
        };

        static_assert(Node::NodeTypeId::NodeTypeIdCount <= std::numeric_limits<uint64_t>::digits);

        static uint64_t typeBit(Node::NodeTypeId::NodeTypeId type) { return uint64_t{1} << type; }

        Builder &structure;
        std::vector<Entry> pending;
        uint64_t activeTypes = 0;
        size_t orderedStart = 0;

        void emit(const Entry &entry);

    public:
        explicit StructureWork(Builder &structure) : structure(structure) {}

        void add(const ASTNode *astNode, const Node::NodeWithType &node, bool isMustHave, bool appendUnknown = false) {
            const Entry entry{astNode, node, isMustHave, appendUnknown};
            if (pending.size() == orderedStart && (activeTypes & typeBit(node.nodeTypeId)) == 0) {
                emit(entry);
            } else {
                pending.push_back(entry);
            }
        }

        void addEllipsis() {
            if (pending.size() == orderedStart) {
                structure.appendSpace().appendString(u"...");
            } else {
                pending.push_back({nullptr, {}, false, false, true});
            }
        }

        void run(const ASTNode &astNode);
    };

    template<class NodeType, class = void>
    struct CommandStructure {
        template<class Builder>
        static bool collectStructure(const ASTNode *astNode, const NodeType &node, Builder &structure, bool isMustHave, StructureWork<Builder> &work, bool appendUnknown) {
            return false;
        }
    };

    template<bool isJson>
    struct CommandStructure<Node::NodeTemplateBoolean<isJson>> {
        template<class Builder>
        static bool collectStructure(const ASTNode *astNode, const Node::NodeTemplateBoolean<isJson> &node, Builder &structure, bool isMustHave, StructureWork<Builder> &work, bool appendUnknown) {
            if (node.brief.has_value()) {
                structure.appendStringWithBracket(isMustHave, node.brief.value());
            } else if (node.description.has_value()) {
                structure.appendStringWithBracket(isMustHave, node.description.value());
            } else {
                structure.appendStringWithBracket(isMustHave, u"布尔值");
            }
            return true;
        }
    };

    template<class T, bool isJson>
    struct CommandStructure<Node::NodeTemplateNumber<T, isJson>> {
        template<class Builder>
        static bool collectStructure(const ASTNode *astNode, const Node::NodeTemplateNumber<T, isJson> &node, Builder &structure, bool isMustHave, StructureWork<Builder> &work, bool appendUnknown) {
            constexpr auto defaultStr = std::numeric_limits<T>::is_integer ? u"整数" : u"数字";
            if (node.brief.has_value()) {
                structure.appendStringWithBracket(isMustHave, node.brief.value());
            } else if (node.description.has_value()) {
                structure.appendStringWithBracket(isMustHave, node.description.value());
            } else {
                structure.appendStringWithBracket(isMustHave, defaultStr);
            }
            return true;
        }
    };

    template<>
    struct CommandStructure<Node::NodeBlock> {
        template<class Builder>
        static bool collectStructure(const ASTNode *astNode, const Node::NodeBlock &node, Builder &structure, bool isMustHave, StructureWork<Builder> &work, bool appendUnknown) {
            structure.appendStringWithBracket(isMustHave, u"方块ID");
            if (node.nodeBlockType == Node::NodeBlockType::BLOCK_WITH_BLOCK_STATE) [[likely]] {
                structure.appendStringWithBracket(false, u"方块状态");
            }
            return true;
        }
    };

    template<>
    struct CommandStructure<Node::NodeCommand> {
        template<class Builder>
        static bool collectStructure(const ASTNode *astNode, const Node::NodeCommand &node, Builder &structure, bool isMustHave, StructureWork<Builder> &work, bool appendUnknown) {
            if (astNode == nullptr || astNode->childNodes.size() < 2 || astNode->tokens.size() < 2) {
                structure.appendStringWithBracket(isMustHave, u"命令");
            } else {
                structure.appendSpace().appendString(astNode->childNodes[0].tokens.string());
                const auto &usage = astNode->childNodes[1];
                work.add(&usage, usage.node, isMustHave);
            }
            return true;
        }
    };

    template<>
    struct CommandStructure<Node::NodeCommandName> {
        template<class Builder>
        static bool collectStructure(const ASTNode *astNode, const Node::NodeCommandName &node, Builder &structure, bool isMustHave, StructureWork<Builder> &work, bool appendUnknown) {
            if (node.brief.has_value()) {
                structure.appendStringWithBracket(isMustHave, node.brief.value());
            } else {
                structure.appendStringWithBracket(isMustHave, u"命令名");
            }
            return true;
        }
    };

    template<>
    struct CommandStructure<Node::NodeIntegerWithUnit> {
        template<class Builder>
        static bool collectStructure(const ASTNode *astNode, const Node::NodeIntegerWithUnit &node, Builder &structure, bool isMustHave, StructureWork<Builder> &work, bool appendUnknown) {
            if (node.brief.has_value()) {
                structure.appendStringWithBracket(isMustHave, node.brief.value());
            } else if (node.description.has_value()) {
                structure.appendStringWithBracket(isMustHave, node.description.value());
            } else {
                structure.appendStringWithBracket(isMustHave, u"可能带单位的整数");
            }
            return true;
        }
    };

    template<>
    struct CommandStructure<Node::NodeItem> {
        template<class Builder>
        static bool collectStructure(const ASTNode *astNode, const Node::NodeItem &node, Builder &structure, bool isMustHave, StructureWork<Builder> &work, bool appendUnknown) {
            switch (node.nodeItemType) {
                case Node::NodeItemType::ITEM_GIVE:
                    work.add(nullptr, node.nodeItemId, isMustHave, true);
                    work.add(nullptr, Node::NodeItem::nodeCount, false, true);
                    work.add(nullptr, Node::NodeItem::nodeAllData, false, true);
                    work.add(nullptr, node.nodeComponent, false, true);
                    break;
                case Node::NodeItemType::ITEM_CLEAR:
                    work.add(nullptr, node.nodeItemId, isMustHave, true);
                    work.add(nullptr, Node::NodeItem::nodeAllData, false, true);
                    work.add(nullptr, Node::NodeItem::nodeCount, false, true);
                    break;
                default:
                    work.add(nullptr, node.nodeItemId, isMustHave, true);
                    work.add(nullptr, Node::NodeItem::nodeCount, false, true);
                    work.add(nullptr, Node::NodeItem::nodeAllData, false, true);
                    work.add(nullptr, node.nodeComponent, false, true);
                    break;
            }
            return true;
        }
    };

    template<>
    struct CommandStructure<Node::NodeJson> {
        template<class Builder>
        static bool collectStructure(const ASTNode *astNode, const Node::NodeJson &node, Builder &structure, bool isMustHave, StructureWork<Builder> &work, bool appendUnknown) {
            if (node.brief.has_value()) {
                structure.appendStringWithBracket(isMustHave, node.brief.value());
            } else if (node.description.has_value()) {
                structure.appendStringWithBracket(isMustHave, node.description.value());
            } else {
                structure.appendStringWithBracket(isMustHave, u"JSON文本");
            }
            return true;
        }
    };

    template<>
    struct CommandStructure<Node::NodeLF> {
        template<class Builder>
        static bool collectStructure(const ASTNode *astNode, const Node::NodeLF &node, Builder &structure, bool isMustHave, StructureWork<Builder> &work, bool appendUnknown) {
            structure.appendSymbol(u'\n');
            return true;
        }
    };

    template<>
    struct CommandStructure<Node::NodeNamespaceId> {
        template<class Builder>
        static bool collectStructure(const ASTNode *astNode, const Node::NodeNamespaceId &node, Builder &structure, bool isMustHave, StructureWork<Builder> &work, bool appendUnknown) {
            if (node.brief.has_value()) {
                structure.appendStringWithBracket(isMustHave, node.brief.value());
            } else if (node.description.has_value()) {
                structure.appendStringWithBracket(isMustHave, node.description.value());
            } else {
                structure.appendStringWithBracket(isMustHave, u"ID");
            }
            return true;
        }
    };

    template<>
    struct CommandStructure<Node::NodeNormalId> {
        template<class Builder>
        static bool collectStructure(const ASTNode *astNode, const Node::NodeNormalId &node, Builder &structure, bool isMustHave, StructureWork<Builder> &work, bool appendUnknown) {
            if (node.brief.has_value()) {
                structure.appendStringWithBracket(isMustHave, node.brief.value());
            } else if (node.description.has_value()) {
                structure.appendStringWithBracket(isMustHave, node.description.value());
            } else {
                structure.appendStringWithBracket(isMustHave, u"ID");
            }
            return true;
        }
    };

    template<>
    struct CommandStructure<Node::NodePerCommand> {
        template<class Builder>
        static bool collectStructure(const ASTNode *astNode, const Node::NodePerCommand &node, Builder &structure, bool isMustHave, StructureWork<Builder> &work, bool appendUnknown) {
            const auto &bestNode = astNode->getBestNode();
            work.add(&bestNode, bestNode.node, isMustHave, true);
            return true;
        }
    };

    template<>
    struct CommandStructure<Node::NodePosition> {
        template<class Builder>
        static bool collectStructure(const ASTNode *astNode, const Node::NodePosition &node, Builder &structure, bool isMustHave, StructureWork<Builder> &work, bool appendUnknown) {
            if (node.brief.has_value()) {
                structure.appendStringWithBracket(isMustHave, node.brief.value());
            } else {
                structure.appendStringWithBracket(isMustHave, u"位置");
            }
            return true;
        }
    };

    template<>
    struct CommandStructure<Node::NodeRange> {
        template<class Builder>
        static bool collectStructure(const ASTNode *astNode, const Node::NodeRange &node, Builder &structure, bool isMustHave, StructureWork<Builder> &work, bool appendUnknown) {
            if (node.brief.has_value()) {
                structure.appendStringWithBracket(isMustHave, node.brief.value());
            } else if (node.description.has_value()) {
                structure.appendStringWithBracket(isMustHave, node.description.value());
            } else {
                structure.appendStringWithBracket(isMustHave, u"范围");
            }
            return true;
        }
    };

    template<>
    struct CommandStructure<Node::NodeRelativeFloat> {
        template<class Builder>
        static bool collectStructure(const ASTNode *astNode, const Node::NodeRelativeFloat &node, Builder &structure, bool isMustHave, StructureWork<Builder> &work, bool appendUnknown) {
            if (node.brief.has_value()) {
                structure.appendStringWithBracket(isMustHave, node.brief.value());
            } else if (node.description.has_value()) {
                structure.appendStringWithBracket(isMustHave, node.description.value());
            } else {
                structure.appendStringWithBracket(isMustHave, u"坐标");
            }
            return true;
        }
    };

    template<>
    struct CommandStructure<Node::NodeRepeat> {
        template<class Builder>
        static bool collectStructure(const ASTNode *astNode, const Node::NodeRepeat &node, Builder &structure, bool isMustHave, StructureWork<Builder> &work, bool appendUnknown) {
            bool isAddMoreSymbol = false;
            bool isAddMiddle = false;
            if (astNode != nullptr) {
                for (const auto &item: astNode->childNodes) {
                    //如果内容为空，就跳过
                    if (item.tokens.isEmpty() || item.tokens.isAllSpace()) [[unlikely]] {
                        continue;
                    }
                    //获取结构
                    const ASTNode &astNode1 = item.whichBest == 0 ? item.getBestNode().getBestNode() : item.getBestNode();
                    auto node1 = reinterpret_cast<const Node::NodeAnd *>(astNode1.node.data);
                    size_t astNodeSize = astNode1.childNodes.size();
                    size_t nodeSize = node1->childNodes.size();
                    if (astNode1.isError() || item.whichBest == 1) [[likely]] {
                        for (size_t i = 0; i < nodeSize; ++i) {
                            if (i < astNodeSize) [[likely]] {
                                const auto &item2 = astNode1.childNodes[i];
                                work.add(&item2, item2.node, true, true);
                            } else {
                                work.add(nullptr, node1->childNodes[i], true, true);
                            }
                            isAddMiddle = true;
                        }
                    } else {
                        if (!isAddMoreSymbol) {
                            isAddMoreSymbol = true;
                            work.addEllipsis();
                        }
                    }
                    if (item.whichBest == 1) [[unlikely]] {
                        //如果是结束语句，就不继续执行了
                        return true;
                    }
                }
            }
            //如果没有遇到结束语句，添加...和结束语句的结构
            if (!isAddMoreSymbol || isAddMiddle) {
                work.addEllipsis();
            }
            for (const auto &item: reinterpret_cast<const Node::NodeAnd *>(reinterpret_cast<const Node::NodeOr *>(node.nodeElement.data)->childNodes[1].data)->childNodes) {
                work.add(nullptr, item, true);
            }
            return true;
        }
    };

    template<>
    struct CommandStructure<Node::NodeString> {
        template<class Builder>
        static bool collectStructure(const ASTNode *astNode, const Node::NodeString &node, Builder &structure, bool isMustHave, StructureWork<Builder> &work, bool appendUnknown) {
            if (node.brief.has_value()) {
                structure.appendStringWithBracket(isMustHave, node.brief.value());
            } else if (node.description.has_value()) {
                structure.appendStringWithBracket(isMustHave, node.description.value());
            } else {
                structure.appendStringWithBracket(isMustHave, u"字符串");
            }
            return true;
        }
    };

    template<>
    struct CommandStructure<Node::NodeTargetSelector> {
        template<class Builder>
        static bool collectStructure(const ASTNode *astNode, const Node::NodeTargetSelector &node, Builder &structure, bool isMustHave, StructureWork<Builder> &work, bool appendUnknown) {
            if (node.brief.has_value()) {
                structure.appendStringWithBracket(isMustHave, node.brief.value());
            } else {
                structure.appendStringWithBracket(isMustHave, u"目标选择器");
            }
            return true;
        }
    };

    template<>
    struct CommandStructure<Node::NodeText> {
        template<class Builder>
        static bool collectStructure(const ASTNode *astNode, const Node::NodeText &node, Builder &structure, bool isMustHave, StructureWork<Builder> &work, bool appendUnknown) {
            structure.appendSpace().appendString(node.data->name);
            return true;
        }
    };

    template<>
    struct CommandStructure<Node::NodeWrapped> {
        template<class Builder>
        static bool collectStructure(const ASTNode *astNode, const Node::NodeWrapped &node, Builder &structure, bool isMustHave, StructureWork<Builder> &work, bool appendUnknown) {
            if (astNode == nullptr || (astNode->mode == ASTNodeMode::NONE && astNode->isAllSpaceError())) {
                work.add(nullptr, node.innerNode, isMustHave, true);
                if (isMustHave) {
                    if (node.hasNextLF) {
                        isMustHave = false;
                    }
                }
                if (!node.nextNodes.empty()) {
                    work.add(nullptr, *node.nextNodes[0], isMustHave, true);
                }
                return true;
            } else {
                work.add(&astNode->childNodes[0], node.innerNode, isMustHave, true);
                if (node.nextNodes.empty()) {
                    return true;
                }
                if (isMustHave) {
                    if (node.hasNextLF) {
                        isMustHave = false;
                    }
                }
                if (astNode->childNodes.size() < 2) {
                    work.add(nullptr, *node.nextNodes[0], isMustHave, appendUnknown);
                } else {
                    const auto &bestASTNode = astNode->childNodes[1].getBestNode();
                    work.add(&bestASTNode, bestASTNode.node, isMustHave, appendUnknown);
                }
                return true;
            }
        }
    };

    template<class Builder>
    void StructureWork<Builder>::emit(const Entry &entry) {
        if (entry.ellipsis) {
            structure.appendSpace().appendString(u"...");
            return;
        }
        const auto previous = std::exchange(orderedStart, pending.size());
        const auto bit = typeBit(entry.node.nodeTypeId);
        activeTypes |= bit;
        const bool hasStructure = Node::dispatchNodeType(entry.node.nodeTypeId, [&]<class NodeType>() {
            return CommandStructure<NodeType>::collectStructure(entry.astNode,
                                                                *reinterpret_cast<const NodeType *>(entry.node.data),
                                                                structure, entry.isMustHave, *this, entry.appendUnknown);
        });
        if (!hasStructure && entry.appendUnknown) structure.appendUnknown(entry.isMustHave);
        activeTypes &= ~bit;
        orderedStart = previous;
    }

    template<class Builder>
    void StructureWork<Builder>::run(const ASTNode &astNode) {
        add(&astNode, astNode.node, true);
        std::ranges::reverse(pending);
        while (!pending.empty()) {
            const auto entry = pending.back();
            pending.pop_back();
            const auto start = pending.size();
            emit(entry);
            // 递归引用后排队的条目要保持原有输出顺序。
            std::ranges::reverse(pending.begin() + static_cast<std::ptrdiff_t>(start), pending.end());
        }
    }

    std::u16string getStructure(const ASTNode &astNode) {
        // 先按同一套输出规则精确计长，包含尚未输入的参数、空格和括号；
        // 计长阶段不构造字符串，写入阶段直接使用一次分配的缓冲区。
        StructureLengthBuilder lengthBuilder;
        StructureWork(lengthBuilder).run(astNode);
        std::u16string result(lengthBuilder.size(), u'\0');
        StructureBuilder structureBuilder(result.data());
        StructureWork(structureBuilder).run(astNode);
        while (!result.empty() && result[result.size() - 1] == '\n') [[unlikely]] {
            result.pop_back();
        }
        return result;
    }

}// namespace CHelper::CommandStructure
