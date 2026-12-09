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
#include <chelper/node/CommandNode.h>
#include <chelper/node/GrammarValidation.h>
#include <chelper/node/NodeInitialization.h>
#include <chelper/node/NodeType.h>
#include <chelper/resources/CPack.h>
#include <concepts>
#include <cstddef>
#include <fmt/xchar.h>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utf8.h>
#include <utility>
#include <vector>

namespace CHelper::Node {

    //仅对NodeSerializable派生类型生效，非序列化节点(NodeWrapped/NodeEntry等)编译期跳过
    template<class NodeType>
    void applyTypeDefault(NodeType &node) {
        if constexpr (std::derived_from<NodeType, NodeSerializable>) {
            if (!node.isMustAfterSpace.has_value()) [[unlikely]] {
                node.isMustAfterSpace = NodeTypeDetail<NodeType::nodeTypeId>::isMustAfterSpace;
            }
        }
    }

    template<class NodeType>
    struct NodeInitialization {
        static void init(NodeType &node, const CPack &cpack) {
        }
    };

    template<>
    struct NodeInitialization<NodeWildcardArgument> {
        static void init(NodeWildcardArgument &node, const CPack &) {
            if (!node.wildcard && node.wildcardDescription.has_value() && !node.wildcardDescription->empty()) {
                node.wildcard = std::make_unique<NodeSingleSymbol>(u'*', std::u16string(*node.wildcardDescription));
            }
        }
    };

    template<>
    struct NodeInitialization<NodeInteger> : NodeInitialization<NodeWildcardArgument> {};

    template<>
    struct NodeInitialization<NodeBlock> {
        static void init(NodeBlock &node, const CPack &cpack) {
            node.blockIds = cpack.blockIds;
            node.nodeBlockId = NodeNamespaceId("BLOCK_ID", u"方块ID", "block", true);
            initNode(node.nodeBlockId, cpack);
        }
    };

    template<>
    struct NodeInitialization<NodeCommand> {
        static void init(NodeCommand &node, const CPack &cpack) {
            node.commands = cpack.commands.get();
        }
    };

    template<>
    struct NodeInitialization<NodeCommandName> {
        static void init(NodeCommandName &node, const CPack &cpack) {
            node.commands = cpack.commands.get();
        }
    };

    template<>
    struct NodeInitialization<NodeIntegerWithUnit> {
        static void init(NodeIntegerWithUnit &node, const CPack &cpack) {
            node.nodeUnits = NodeNormalId("UNITS", u"单位", node.units, false);
            for (const auto &id: *node.units) id->buildHash();
            node.nodeIntegerWithUnit = NodeAnd({NodeIntegerWithUnit::nodeInteger, node.nodeUnits});
            node.nodeIntegerMaybeHaveUnit = NodeOr({node.nodeIntegerWithUnit, NodeIntegerWithUnit::nodeInteger}, false, true);
        }
    };

    template<>
    struct NodeInitialization<NodeItem> {
        static void init(NodeItem &node, const CPack &cpack) {
            node.itemIds = cpack.itemIds;
            node.nodeItemId = NodeNamespaceId("ITEM_ID", u"物品ID", "item", true);
            node.nodeComponent = NodeJson("ITEM_COMPONENT", u"物品组件", "components");
            initNode(node.nodeItemId, cpack);
            initNode(node.nodeComponent, cpack);
        }
    };

    template<>
    struct NodeInitialization<NodeJson> {

        static void init(NodeJson &node, const CPack &cpack) {
            for (const auto &item: cpack.jsonNodes) {
                if (item.id == node.key) [[unlikely]] {
                    node.nodeJson = item;
                    return;
                }
            }
            throw std::runtime_error(fmt::format("failed to find json data in the cpack -> {}", node.key));
        }
    };

    template<>
    struct NodeInitialization<NodeNamespaceId> {
        static void init(NodeNamespaceId &node, const CPack &cpack) {
            const auto localContents = node.contents.value_or(nullptr);
            node.customContents = node.key.has_value() ? cpack.getNamespaceId(node.key.value()) : localContents;
            if (node.customContents == nullptr) [[unlikely]] {
                if (node.key.has_value()) [[unlikely]] {
                    throw std::runtime_error(fmt::format("failed to find namespace id in the cpack -> {}", node.key.value()));
                } else {
                    throw std::runtime_error("missing content");
                }
            }
            node.literalContents.reset();
            if (!localContents) return;

            decltype(node.customContents) combined;
            for (const auto &id: *localContents) {
                id->buildHash();
                if (node.key.has_value() && (!id->idNamespace.has_value() || id->idNamespace->empty())) {
                    if (!node.literalContents) {
                        node.literalContents = allocateSharedPmrVectorFromDefault<std::shared_ptr<NormalId>>();
                    }
                    node.literalContents->push_back(id);
                    continue;
                }
                id->getIdWithNamespace()->buildHash();
                if (node.key.has_value()) {
                    if (!combined) {
                        combined = allocateSharedPmrVectorFromDefault<std::shared_ptr<NamespaceId>>();
                        combined->reserve(localContents->size() + node.customContents->size());
                    }
                    combined->push_back(id);
                }
            }
            if (combined) {
                combined->insert(combined->end(), node.customContents->begin(), node.customContents->end());
                node.customContents = std::move(combined);
            }
        }
    };

    template<>
    struct NodeInitialization<NodeNormalId> {
        static void init(NodeNormalId &node, const CPack &cpack) {
            NodeInitialization<NodeWildcardArgument>::init(node, cpack);
            if (node.getNormalIdASTNode == nullptr) [[unlikely]] {
                node.getNormalIdASTNode = [](const NodeWithType &node, TokenReader &tokenReader) -> ASTNode {
                    return tokenReader.readUntilSpace(node);
                };
            }
            if (node.contents.has_value()) [[likely]] {
                node.customContents = node.contents.value();
            } else if (node.key.has_value()) [[likely]] {
                node.customContents = cpack.getNormalId(node.key.value());
            }
            if (node.customContents == nullptr) [[unlikely]] {
                if (node.key.has_value()) [[unlikely]] {
                    throw std::runtime_error(fmt::format("failed to find normal id in the cpack -> {}", node.key.value()));
                } else {
                    throw std::runtime_error("missing content");
                }
            }
            if (node.contents.has_value())
                for (const auto &id: *node.customContents) id->buildHash();
        }
    };

    template<>
    struct NodeInitialization<NodePerCommand> {
        static void init(NodePerCommand &node, const CPack &cpack) {
            for (auto &definition: node.nodes.nodes) {
                initNode(definition, cpack);
            }

#if CHelperDebug
            for (const auto &item: node.wrappedNodes) {
                bool flag1 = item.innerNode.nodeTypeId == NodeTypeId::POSITION ||
                             item.innerNode.nodeTypeId == NodeTypeId::RELATIVE_FLOAT;
                for (const auto &item2: item.nextNodes) {
                    if (item2 == NodeLF::getInstance()) [[unlikely]] {
                        continue;
                    }
                    bool flag2 = item2->innerNode.nodeTypeId == NodeTypeId::POSITION ||
                                 item2->innerNode.nodeTypeId == NodeTypeId::RELATIVE_FLOAT;
                    if (flag1 && flag2 == item2->getNodeSerializable().isMustAfterSpace) [[unlikely]] {
                        throw std::runtime_error(fmt::format(
                                R"(isMustAfterSpace should be {} in node "{}")",
                                item2->getNodeSerializable().isMustAfterSpace ? "false" : "true",
                                item2->getNodeSerializable().id.value_or("UNKNOWN")));
                    }
                }
            }
#endif
        }
    };

    template<>
    struct NodeInitialization<NodeRepeat> {
        static void init(NodeRepeat &node, const CPack &cpack) {
            const auto &it = cpack.repeatNodes.find(node.key);
            if (it != cpack.repeatNodes.end()) [[likely]] {
                node.repeatData = it->second.first;
                node.nodeElement = it->second.second;
                return;
            }
            throw std::runtime_error(fmt::format("fail to find repeat data by id {}", node.key));
        }
    };

    template<>
    struct NodeInitialization<NodeTargetSelector> {
        static void init(NodeTargetSelector &node, const CPack &cpack) {
            NodeInitialization<NodeWildcardArgument>::init(node, cpack);
            const auto *grammar = cpack.getGrammar("target_selector");
            if (grammar == nullptr || grammar->data == nullptr) [[unlikely]] {
                throw std::runtime_error("target selector grammar is not loaded");
            }
            node.nodeTargetSelector = *grammar;
        }
    };

    //nodeKeyContent/nodeKey是从equalDatas派生的数据，与C++侧构造职责一致，在初始化阶段构建
    template<>
    struct NodeInitialization<NodeEqualEntry> {
        static void init(NodeEqualEntry &node, const CPack &cpack, const bool initializeChildren = true) {
            if (node.equalDatas.empty()) [[unlikely]] {
                throw std::runtime_error(
                        fmt::format(R"(equal entry "{}" must have at least one value)", node.id.value_or("UNKNOWN")));
            }
            node.nodeKeyContent = allocateSharedPmrVectorFromDefault<std::shared_ptr<NormalId>>();
            node.nodeKeyContent->reserve(node.equalDatas.size());
            for (const auto &item: node.equalDatas) {
                node.nodeKeyContent->push_back(NormalId::make(item.name, item.description));
                node.nodeKeyContent->back()->buildHash();
            }
            node.nodeKey = NodeNormalId("KEY", u"参数名", node.nodeKeyContent, true);
            for (auto &item: node.equalDatas) {
                if (item.nodeValue.data == nullptr) [[unlikely]] {
                    throw std::runtime_error(
                            fmt::format(R"(equal entry "{}" value node is not linked)", node.id.value_or("UNKNOWN")));
                }
                if (initializeChildren) {
                    initNode(item.nodeValue, cpack);
                }
            }
        }
    };

    template<>
    struct NodeInitialization<NodeAnd> {
        static void init(NodeAnd &node, const CPack &cpack) {
            for (auto &child: node.childNodes) initNode(child, cpack);
        }
    };

    template<>
    struct NodeInitialization<NodeOr> {
        static void init(NodeOr &node, const CPack &cpack) {
            for (auto &child: node.childNodes) initNode(child, cpack);
        }
    };

    template<>
    struct NodeInitialization<NodeList> {
        static void init(NodeList &node, const CPack &cpack) {
            initNode(node.nodeLeft, cpack);
            initNode(node.nodeElement, cpack);
            initNode(node.nodeSeparator, cpack);
            initNode(node.nodeRight, cpack);
        }
    };

    template<>
    struct NodeInitialization<NodeOptional> {
        static void init(NodeOptional &node, const CPack &cpack) { initNode(node.optionalNode, cpack); }
    };

    template<>
    struct NodeInitialization<NodeText> {
        static void init(NodeText &node, const CPack &cpack) {
            node.getTextASTNode = [](const NodeWithType &node, TokenReader &tokenReader) -> ASTNode {
                return tokenReader.readUntilSpace(node);
            };
        }
    };

    //normalId是从symbol/value派生的数据，反序列化只负责读取原始字段，
    //这里和C++侧构造函数(NodeSingleSymbol::NodeSingleSymbol等)保持同一构建时机：加载初始化阶段
    template<>
    struct NodeInitialization<NodeSingleSymbol> {
        static void init(NodeSingleSymbol &node, const CPack &cpack) {
            node.normalId = NormalId::make(std::u16string(1, node.symbol), node.description);
        }
    };

    template<>
    struct NodeInitialization<NodeWrapped> {
        static void init(NodeWrapped &node, const CPack &cpack) {
            initNode(node.innerNode, cpack);
        }
    };

    template<>
    struct NodeInitialization<NodeJsonEntry> {
        static void init(NodeJsonEntry &node, const CPack &cpack) {
        }
        template<class FindNode>
        static void init(NodeJsonEntry &node, const FindNode &findNode) {
            if (node.value.empty()) [[unlikely]] {
                //value为空会产生childNodes为空的OR节点，Parser访问orNode的childNodes[whichBest]时会越界
                throw std::runtime_error(
                        fmt::format(R"(json entry "{}" must have at least one value node)", utf8::utf16to8(node.key)));
            }
            std::pmr::vector<NodeWithType> valueNodes{CPackMemoryRouter::getAllocationResource()};
            valueNodes.reserve(node.value.size());
            for (const auto &item: node.value) {
                valueNodes.emplace_back(findNode(item, node));
            }
            node.nodeKey = NodeText("JSON_OBJECT_ENTRY_KEY", u"JSON对象键",
                                    NormalId::make(fmt::format(u"\"{}\"", node.key), node.description));
            node.nodeValue = NodeOr(std::move(valueNodes), false);
            node.nodeEntry = NodeEntry(node.nodeKey, Node::NodeJsonEntry::nodeSeparator, node.nodeValue);
        }
    };

    template<>
    struct NodeInitialization<NodeJsonList> {
        static void init(NodeJsonList &node, const CPack &cpack) {
        }
        template<class FindNode>
        static void init(NodeJsonList &node, const FindNode &findNode) {
            node.nodeList = NodeList(Node::NodeJsonList::nodeLeft, findNode(node.data, node), Node::NodeJsonList::nodeSeparator, Node::NodeJsonList::nodeRight);
        }
    };

    template<>
    struct NodeInitialization<NodeJsonElement> {
        static void init(NodeJsonElement &node, const CPack &cpack) {
            for (const auto &item: node.nodes.nodes) {
                // Grammar 组合节点的子节点此时仍是 ID，先跳过会解引用子节点的初始化，
                // 等下面完成图绑定后再初始化组合节点。
                if (item.nodeTypeId != NodeTypeId::AND && item.nodeTypeId != NodeTypeId::OR &&
                    item.nodeTypeId != NodeTypeId::LIST && item.nodeTypeId != NodeTypeId::OPTIONAL &&
                    item.nodeTypeId != NodeTypeId::EQUAL_ENTRY) {
                    initNode(item, cpack);
                    //语法资源里的NORMAL_ID（键表/值表）读单个符号界token：
                    //键和值后面紧跟 = ] } 等符号，不能用反序列化默认的readUntilSpace（会吞掉符号）
                    if (item.nodeTypeId == NodeTypeId::NORMAL_ID) [[unlikely]] {
                        auto &normalIdNode = *reinterpret_cast<NodeNormalId *>(item.data);
                        normalIdNode.getNormalIdASTNode = [](const NodeWithType &node, TokenReader &tokenReader) -> ASTNode {
                            return tokenReader.readStringOrNumberASTNode(node);
                        };
                    }
                }
            }

            //按 id 建排序索引（携带原始下标作并列决胜键，重复 id 时与线性首匹配语义一致），
            //图绑定与 start 查找走二分，避免每引用线性扫全表
            struct IdIndexEntry {
                std::string_view id;
                const NodeWithType *node;
                std::size_t order;
            };
            std::vector<IdIndexEntry> idIndex;
            idIndex.reserve(node.nodes.nodes.size());
            for (std::size_t index = 0; index < node.nodes.nodes.size(); ++index) {
                const auto &item = node.nodes.nodes[index];
                if (item.data == nullptr) {
                    continue;
                }
                const auto *serializable = reinterpret_cast<const NodeSerializable *>(item.data);
                if (serializable->id.has_value()) {
                    idIndex.push_back({std::string_view(serializable->id.value()), &item, index});
                }
            }
            std::sort(idIndex.begin(), idIndex.end(), [](const IdIndexEntry &left, const IdIndexEntry &right) {
                if (left.id != right.id) {
                    return left.id < right.id;
                }
                return left.order < right.order;
            });
            const auto findNodeEntry = [&](const std::string_view id) -> const IdIndexEntry * {
                const auto entry = std::lower_bound(idIndex.begin(), idIndex.end(), id,
                                                    [](const IdIndexEntry &left, const std::string_view key) {
                                                        return left.id < key;
                                                    });
                return entry == idIndex.end() || entry->id != id ? nullptr : &*entry;
            };
            const auto findNode = [&](const std::string_view id) -> NodeWithType {
                const auto *entry = findNodeEntry(id);
                if (entry == nullptr) [[unlikely]] {
                    throw std::runtime_error(fmt::format("failed to find node id -> {}", id));
                }
                return *entry->node;
            };
            const auto linkNode = [&](NodeWithType &target, const std::pmr::string &id) {
                if (id.empty()) {
                    throw std::runtime_error("grammar node reference cannot be empty");
                }
                target = findNode(id);
            };
            for (const auto &item: node.nodes.nodes) {
                switch (item.nodeTypeId) {
                    case NodeTypeId::AND: {
                        auto &value = *reinterpret_cast<NodeAnd *>(item.data);
                        value.childNodes.clear();
                        value.childNodes.reserve(value.childNodeIds.size());
                        for (const auto &id: value.childNodeIds) {
                            value.childNodes.emplace_back(findNode(id));
                        }
                        break;
                    }
                    case NodeTypeId::OR: {
                        auto &value = *reinterpret_cast<NodeOr *>(item.data);
                        value.childNodes.clear();
                        value.childNodes.reserve(value.childNodeIds.size());
                        for (const auto &id: value.childNodeIds) {
                            value.childNodes.emplace_back(findNode(id));
                        }
                        break;
                    }
                    case NodeTypeId::LIST: {
                        auto &value = *reinterpret_cast<NodeList *>(item.data);
                        linkNode(value.nodeLeft, value.nodeLeftId);
                        linkNode(value.nodeElement, value.nodeElementId);
                        linkNode(value.nodeSeparator, value.nodeSeparatorId);
                        linkNode(value.nodeRight, value.nodeRightId);
                        value.nodeElementOrRight = NodeOr({value.nodeElement, value.nodeRight}, false);
                        value.nodeSeparatorOrRight = NodeOr({value.nodeSeparator, value.nodeRight}, false);
                        break;
                    }
                    case NodeTypeId::OPTIONAL: {
                        auto &value = *reinterpret_cast<NodeOptional *>(item.data);
                        linkNode(value.optionalNode, value.optionalNodeId);
                        break;
                    }
                    case NodeTypeId::EQUAL_ENTRY: {
                        auto &value = *reinterpret_cast<NodeEqualEntry *>(item.data);
                        for (auto &entry: value.equalDatas) {
                            if (entry.valueNodeId.empty()) [[unlikely]] {
                                throw std::runtime_error(
                                        fmt::format(R"(equal entry "{}" value id cannot be empty)",
                                                    value.id.value_or("UNKNOWN")));
                            }
                            entry.nodeValue = findNode(entry.valueNodeId);
                        }
                        break;
                    }
                    default:
                        break;
                }
            }
            for (const auto &item: node.nodes.nodes) {
                // 定义表已经逐项初始化了叶节点，组合节点也全部完成了绑定。
                // 再沿每个组合节点递归会重复初始化共享子图、重新分配其缓存。
                if (item.nodeTypeId == NodeTypeId::EQUAL_ENTRY) {
                    auto &value = *reinterpret_cast<NodeEqualEntry *>(item.data);
                    applyTypeDefault(value);
                    NodeInitialization<NodeEqualEntry>::init(value, cpack, false);
                } else if (item.nodeTypeId == NodeTypeId::AND || item.nodeTypeId == NodeTypeId::OR ||
                           item.nodeTypeId == NodeTypeId::LIST || item.nodeTypeId == NodeTypeId::OPTIONAL) {
                    dispatchNodeType(item.nodeTypeId, [&]<class NodeType>() {
                        applyTypeDefault(*reinterpret_cast<NodeType *>(item.data));
                    });
                }
            }
            if (node.startNodeId != "LF") [[likely]] {
                //缺失时保持原有报错路径（start.data == nullptr 的后置检查），不在此处抛错
                const auto *entry = findNodeEntry(node.startNodeId);
                if (entry != nullptr) [[likely]] {
                    node.start = *entry->node;
                }
            }
            if (node.start.data == nullptr) [[unlikely]] {
                //start node无法解析时不能继续，否则Parser会使用data为nullptr的节点导致未定义行为
                throw std::runtime_error(fmt::format("unknown start node id: {}", node.startNodeId));
            }
            validateGrammar(node);
            const auto findJsonNode = [&](const std::string_view id, const NodeSerializable &owner) -> NodeWithType {
                const auto *entry = findNodeEntry(id);
                if (entry == nullptr) [[unlikely]] {
                    throw std::runtime_error(
                            fmt::format(R"(unknown node id -> {} (in node "{}"))", id, owner.id.value_or("UNKNOWN")));
                }
                return *entry->node;
            };
            for (auto &item: node.nodes.nodes) {
                if (item.nodeTypeId == NodeTypeId::JSON_LIST) [[unlikely]] {
                    NodeInitialization<NodeJsonList>::init(*reinterpret_cast<NodeJsonList *>(item.data), findJsonNode);
                } else if (item.nodeTypeId == NodeTypeId::JSON_OBJECT) [[unlikely]] {
                    for (auto &item2: reinterpret_cast<NodeJsonObject *>(item.data)->data) {
                        NodeInitialization<NodeJsonEntry>::init(item2, findJsonNode);
                    }
                }
            }
        }
    };

    template<>
    struct NodeInitialization<NodeJsonObject> {
        static void init(NodeJsonObject &node, const CPack &cpack) {
            if (node.data.empty()) [[unlikely]] {
                node.nodeElement1 = std::nullopt;
            } else {
                std::pmr::vector<NodeWithType> nodeElementData{CPackMemoryRouter::getAllocationResource()};
                nodeElementData.reserve(node.data.size());
                for (const auto &item: node.data) {
                    nodeElementData.emplace_back(item);
                }
                node.nodeElement1 = NodeOr(std::move(nodeElementData), false);
            }
            std::pmr::vector<NodeWithType> nodeElementData{CPackMemoryRouter::getAllocationResource()};
            if (node.nodeElement1.has_value()) [[likely]] {
                nodeElementData.reserve(2);
                nodeElementData.emplace_back(node.nodeElement1.value());
            }
            nodeElementData.emplace_back(NodeJsonEntry::getNodeJsonAllEntry());
            node.nodeElement2 = NodeOr(std::move(nodeElementData), false, true);
            node.nodeList = NodeList(NodeJsonObject::nodeListLeft,
                                     node.nodeElement2,
                                     NodeJsonObject::nodeListSeparator,
                                     NodeJsonObject::nodeListRight);
        }
    };

    template<>
    struct NodeInitialization<NodeJsonString> {
        static void init(NodeJsonString &node, const CPack &cpack) {
            if (node.data.has_value()) [[unlikely]] {
                for (const auto &item: node.data.value().nodes) {
                    initNode(item, cpack);
                }
                std::pmr::vector<NodeWithType> nodeDataElement{CPackMemoryRouter::getAllocationResource()};
                nodeDataElement.reserve(node.data.value().nodes.size());
                for (const auto &item: node.data.value().nodes) {
                    nodeDataElement.push_back(item);
                }
                node.nodeData = NodeOr(std::move(nodeDataElement), false);
            }
        }
    };

    void initNode(Node::NodeWithType node, const CPack &cpack) {
        Node::dispatchRecursiveNodeType(node.nodeTypeId, [&]<class NodeType>() {
            auto *typedNode = reinterpret_cast<NodeType *>(node.data);
            applyTypeDefault(*typedNode);
            NodeInitialization<NodeType>::init(*typedNode, cpack);
        });
    }

}// namespace CHelper::Node
