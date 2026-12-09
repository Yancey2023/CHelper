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
#include <array>
#include <chelper/lexer/Lexer.h>
#include <chelper/node/NodeType.h>
#include <chelper/parser/ErrorReasonFactory.h>
#include <chelper/parser/Parser.h>
#include <chelper/resources/CPack.h>
#include <chelper/util/JsonUtil.h>
#include <chelper/util/Logging.h>
#include <chelper/util/StackTask.h>
#include <cstddef>
#include <cstdint>
#include <fmt/format.h>
#include <limits>
#include <memory>
#include <memory_resource>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <xxhash.h>

namespace CHelper::Parser {

    namespace {
        // 内层字符串经常是重复的短 ID。只共享已完成的词法结果，每次仍单独解析 AST 和诊断。
        // 缓存限定在一次顶层解析内，不保留输入视图，也不跨上下文或线程共享可变状态。
        struct InnerLexerCache {
            std::pmr::memory_resource *resource;
            std::array<std::shared_ptr<LexerResult>, 4> recent;
            size_t next = 0;

            explicit InnerLexerCache(std::pmr::memory_resource *resource) : resource(resource) {}
        };

        thread_local InnerLexerCache *currentInnerLexerCache = nullptr;

        class InnerLexerScope {
            std::optional<InnerLexerCache> local;
            InnerLexerCache *previous = currentInnerLexerCache;

        public:
            InnerLexerScope() {
                auto *resource = CPackMemoryRouter::getAllocationResource();
                // 自定义节点可在解析中切换分配作用域；这些结果不能借用父作用域的存储。
                if (previous == nullptr || previous->resource != resource) currentInnerLexerCache = &local.emplace(resource);
            }

            ~InnerLexerScope() { currentInnerLexerCache = previous; }

            InnerLexerScope(const InnerLexerScope &) = delete;
            InnerLexerScope &operator=(const InnerLexerScope &) = delete;

            std::shared_ptr<LexerResult> lex(std::u16string_view content) {
                // 顶层输入不缓存；最多四项且各有长度上限，不随命令长度增加。
                if (local.has_value() || content.size() > 256) return Lexer::lex(content);
                for (const auto &recent: previous->recent) {
                    if (recent != nullptr && std::u16string_view(recent->content) == content) return recent;
                }
                auto result = Lexer::lex(content);
                previous->recent[previous->next] = result;
                previous->next = (previous->next + 1) % previous->recent.size();
                return result;
            }
        };

        //Debug 下校验解析过程没有丢失或重复消费 token；Release 编译为空
        void debugCheckTokenIndex([[maybe_unused]] const Node::NodeWithType &node,
                                  [[maybe_unused]] size_t index,
                                  [[maybe_unused]] TokenReader &tokenReader) {
#if CHelperDebug
            if (index != tokenReader.indexStack.size()) [[unlikely]] {
                throw std::runtime_error(
                        fmt::format("TokenReaderIndexError: {}", Node::getNodeTypeName(node.nodeTypeId)));
            }
#endif
        }
    }// namespace

    using ParseTask = StackTask<ASTNode>;

    ParseTask parseNode(const Node::NodeWithType &node, TokenReader &tokenReader);
    ParseTask parseContent(std::u16string_view content, Node::NodeWithType mainNode);

    namespace {
        // 调用前收集诊断参数，进入函数后才移动子树，避免参数求值顺序影响 token 视图。
        ASTNode wrapWithError(const Node::NodeWithType &node, ASTNode &&child,
                              std::shared_ptr<ErrorReason> errorReason) {
            TokensView tokens = child.tokens;
            return ASTNode::andNode(node, ASTNode::children(std::move(child)), std::move(tokens), std::move(errorReason));
        }

        ASTNode replaceWithError(const Node::NodeWithType &node, ASTNode &&result,
                                 std::shared_ptr<ErrorReason> errorReason) {
            return ASTNode::simpleNode(node, std::move(result.tokens), std::move(errorReason));
        }
    }// namespace

    ASTNode wrapChild(const Node::NodeWithType &node, ASTNode &&child,
                      ASTNodeId::ASTNodeId astNodeId = ASTNodeId::NONE) {
        TokensView tokens = child.tokens;
        return ASTNode::andNode(node, ASTNode::children(std::move(child)), std::move(tokens), nullptr, astNodeId);
    }

    template<class NodeType>
    struct Parser {
    };

    template<>
    struct Parser<Node::NodeWildcardArgument> {
        static std::optional<ASTNode> tryParseWildcard(const Node::NodeWildcardArgument &node, TokenReader &tokenReader,
                                                       bool allowQuoted = false) {
            if (!node.wildcard) {
                return std::nullopt;
            }
            const auto start = tokenReader.index;
            auto tokens = tokenReader.readTokenView();
            const auto literal = tokens.string();
            if (literal == u"*" || (allowQuoted && literal == u"\"*\"")) {
                return ASTNode::simpleNode(*node.wildcard, std::move(tokens));
            }
            tokenReader.index = start;
            return std::nullopt;
        }
    };

    template<>
    struct Parser<Node::NodeWrapped> {
        static ParseTask getASTNodeWithIsMustAfterSpace(const Node::NodeWrapped &node, TokenReader &tokenReader, bool isMustAfterSpace) {
            //空格检测
            bool isMustAfterSpace0 = reinterpret_cast<const Node::NodeSerializable *>(node.innerNode.data)->getIsMustAfterSpace();
            if (node.innerNode.nodeTypeId != Node::NodeTypeId::REPEAT) {
                tokenReader.push();
                if ((isMustAfterSpace0 || isMustAfterSpace) && node.innerNode.nodeTypeId != Node::NodeTypeId::LF && tokenReader.skipSpace() == 0) [[unlikely]] {
                    TokensView tokens = tokenReader.collect();
                    auto errorReason = ErrorReasons::requireSpace(ErrorReasonLevel::REQUIRE_SPACE, tokens);
                    co_return ASTNode::simpleNode(node, std::move(tokens), std::move(errorReason));
                }
                tokenReader.pop();
            }
            //当前节点
            tokenReader.push();
            size_t index = tokenReader.indexStack.size();
            ASTNode currentASTNode = co_await parseNode(node.innerNode, tokenReader);
            debugCheckTokenIndex(node.innerNode, index, tokenReader);
            if (currentASTNode.isError() || node.nextNodes.empty()) [[unlikely]] {
                co_return ASTNode::andNode(node, ASTNode::children(std::move(currentASTNode)), tokenReader.collect());
            }
            //子节点
            std::pmr::vector<ASTNode> childASTNodes(getASTMemoryResource());
            childASTNodes.reserve(node.nextNodes.size());
            for (const auto &item: node.nextNodes) {
                tokenReader.push();
                childASTNodes.push_back(co_await getASTNodeWithIsMustAfterSpace(*item, tokenReader, isMustAfterSpace0));
                tokenReader.restore();
            }
            tokenReader.push();
            tokenReader.skipToLF();
            ASTNode nextASTNode = ASTNode::orNode(node, std::move(childASTNodes), tokenReader.collect());
            co_return ASTNode::andNode(node, ASTNode::children(std::move(currentASTNode), std::move(nextASTNode)), tokenReader.collect());
        }

        static ParseTask getASTNode(const Node::NodeWrapped &node, TokenReader &tokenReader) {
            return getASTNodeWithIsMustAfterSpace(node, tokenReader, false);
        }
    };

    template<>
    struct Parser<Node::NodeJsonElement> {
        static ParseTask getASTNode(const Node::NodeJsonElement &node, TokenReader &tokenReader) {
            co_return wrapChild(node, co_await parseNode(node.start, tokenReader));
        }
    };

    template<>
    struct Parser<Node::NodeJsonEntry> {
        static ParseTask getASTNode(const Node::NodeJsonEntry &node, TokenReader &tokenReader) {
            co_return wrapChild(node, co_await parseNode(node.nodeEntry.has_value() ? node.nodeEntry.value() : Node::NodeJsonEntry::nodeAllEntry, tokenReader));
        }
    };

    template<>
    struct Parser<Node::NodeJsonList> {
        static ParseTask getASTNode(const Node::NodeJsonList &node, TokenReader &tokenReader) {
            if (!node.nodeList.has_value()) [[unlikely]] {
                co_return wrapChild(node, co_await parseNode(CHelper::Node::NodeJsonList::nodeAllList, tokenReader), ASTNodeId::NODE_JSON_ALL_LIST);
            }
            tokenReader.push();
            ASTNode result1 = co_await parseNode(node.nodeList.value(), tokenReader);
            if (!result1.isError()) [[likely]] {
                co_return ASTNode::andNode(node, ASTNode::children(std::move(result1)), tokenReader.collect());
            }
            size_t index1 = tokenReader.index;
            tokenReader.restore();
            tokenReader.push();
            ASTNode result2 = wrapChild(node, co_await parseNode(CHelper::Node::NodeJsonList::nodeAllList, tokenReader), ASTNodeId::NODE_JSON_ALL_LIST);
            size_t index2 = tokenReader.index;
            tokenReader.restore();
            tokenReader.push();
            tokenReader.index = result1.isError() ? index2 : index1;
            co_return ASTNode::orNode(node, ASTNode::children(std::move(result1), std::move(result2)), tokenReader.collect());
        }
    };

    template<>
    struct Parser<Node::NodeJsonNull> {
        static ASTNode getASTNode(const Node::NodeJsonNull &node, TokenReader &tokenReader) {
            tokenReader.push();
            auto result = tokenReader.readStringASTNode(node);
            tokenReader.pop();
            std::u16string_view str = result.tokens.string();
            if (str.empty()) [[likely]] {
                return wrapWithError(node, std::move(result), ErrorReasons::emptyNull(ErrorReasonLevel::CONTENT_ERROR, result.tokens));
            } else if (str != u"null") [[likely]] {
                return wrapWithError(node, std::move(result), ErrorReasons::invalidNull(ErrorReasonLevel::CONTENT_ERROR, result.tokens, str));
            }
            return result;
        }
    };

    template<>
    struct Parser<Node::NodeJsonObject> {
        static ParseTask getASTNode(const Node::NodeJsonObject &node, TokenReader &tokenReader) {
            co_return wrapChild(node, co_await parseNode(node.nodeList, tokenReader));
        }
    };

    template<>
    struct Parser<Node::NodeJsonString> {
        static ParseTask getASTNode(const Node::NodeJsonString &node, TokenReader &tokenReader) {
            // 最终错误只由 JSON 字符串规则决定，不需要临时的通用字符串 AST。
            TokensView tokens = tokenReader.readTokenView();
            std::u16string_view str = tokens.string();
            if (str.empty()) [[unlikely]] {
                auto errorReason = ErrorReasons::emptyString(ErrorReasonLevel::INCOMPLETE, tokens);
                return ASTNode::simpleNode(node, std::move(tokens), std::move(errorReason));
            } else if (str[0] != '"') [[unlikely]] {
                auto errorReason = ErrorReasons::quotedStringRequired(ErrorReasonLevel::CONTENT_ERROR, tokens, str);
                return ASTNode::simpleNode(node, std::move(tokens), std::move(errorReason));
            }
            std::shared_ptr<ErrorReason> errorReason;
            if (str.size() <= 1 || str[str.size() - 1] != '"') [[likely]] {
                errorReason = ErrorReasons::quotedStringRequired(ErrorReasonLevel::CONTENT_ERROR, tokens, str);
            }
            if (!node.data.has_value() || node.data->nodes.empty()) [[likely]] {
                return ASTNode::simpleNode(node, std::move(tokens), std::move(errorReason));
            }
            return parseInnerString(node, std::move(tokens), std::move(errorReason));
        }

        static ParseTask parseInnerString(const Node::NodeJsonString &node, TokensView tokens,
                                          std::shared_ptr<ErrorReason> errorReason) {
            auto decoded = JsonUtil::DecodedStringView(tokens.string());
            const size_t startIndex = tokens.startIndex;
            if (decoded.errorReason != nullptr) {
                decoded.errorReason->start += startIndex;
                decoded.errorReason->end += startIndex;
                auto child = ASTNode::simpleNode(node, tokens, decoded.errorReason);
                co_return ASTNode::andNode(node, ASTNode::children(std::move(child)), std::move(tokens),
                                           std::move(errorReason), ASTNodeId::NODE_STRING_INNER);
            }

            auto child = co_await parseContent(decoded.string(), node.nodeData);
            auto result = ASTNode::andNode(node, ASTNode::children(std::move(child)), std::move(tokens),
                                           errorReason, ASTNodeId::NODE_STRING_INNER);
            // 内层诊断的位置属于解码后的字符串，转义序列使偏移量不再固定。
            if (errorReason == nullptr) {
                for (auto &item: result.errorReasons) {
                    item->start = decoded.convert(item->start) + startIndex;
                    item->end = decoded.convert(item->end) + startIndex;
                }
            }
            co_return result;
        }
    };

    template<>
    struct Parser<Node::NodeBlock> {
        static ParseTask getASTNode(const Node::NodeBlock &node, TokenReader &tokenReader) {
            tokenReader.push();
            ASTNode blockId = wrapChild(node, co_await parseNode(node.nodeBlockId, tokenReader), ASTNodeId::NODE_BLOCK_BLOCK_ID);
            if (node.nodeBlockType == Node::NodeBlockType::BLOCK || blockId.isError()) [[unlikely]] {
                tokenReader.pop();
                co_return blockId;
            }
            tokenReader.push();
            ASTNode blockStateLeftBracket = co_await parseNode(CHelper::Node::NodeBlock::nodeBlockStateLeftBracket, tokenReader);
            tokenReader.restore();
            if (blockStateLeftBracket.isError()) [[likely]] {
                co_return ASTNode::andNode(node, ASTNode::children(std::move(blockId)), tokenReader.collect(),
                                           nullptr, ASTNodeId::NODE_BLOCK_BLOCK_AND_BLOCK_STATE);
            }
            std::u16string_view str = blockId.tokens.string();
            XXH64_hash_t strHash = XXH3_64bits(str.data(), str.size() * sizeof(decltype(str)::value_type));
            std::shared_ptr<NamespaceId> currentBlock = nullptr;
            for (const auto &item: *node.blockIds->blockStateValues) {
                if (item->fastMatch(strHash) || item->getIdWithNamespace()->fastMatch(strHash)) [[unlikely]] {
                    currentBlock = item;
                    break;
                }
            }
            auto nodeBlockState = currentBlock == nullptr
                                          ? BlockId::getNodeAllBlockState()
                                          : std::static_pointer_cast<BlockId>(currentBlock)->getNode(node.blockIds->blockPropertyDescriptions);
            auto astNodeBlockState = wrapChild(node, co_await parseNode(nodeBlockState, tokenReader), ASTNodeId::NODE_BLOCK_BLOCK_STATE);
            co_return ASTNode::andNode(node, ASTNode::children(std::move(blockId), std::move(astNodeBlockState)), tokenReader.collect(),
                                       nullptr, ASTNodeId::NODE_BLOCK_BLOCK_AND_BLOCK_STATE);
        }
    };

    template<>
    struct Parser<Node::NodeCommand> {
        static ParseTask getASTNode(const Node::NodeCommand &node, TokenReader &tokenReader) {
            tokenReader.push();
            ASTNode commandStart = co_await parseNode(Node::NodeCommand::nodeCommandStart, tokenReader);
            if (commandStart.isError()) [[unlikely]] {
                tokenReader.restore();
                tokenReader.push();
            }
            ASTNode commandName = tokenReader.readStringASTNode(node, ASTNodeId::NODE_COMMAND_COMMAND_NAME);
            if (commandName.tokens.size() == 0) [[unlikely]] {
                TokensView tokens = tokenReader.collect();
                co_return ASTNode::andNode(node, ASTNode::children(std::move(commandName)), tokens, ErrorReasons::emptyCommandName(ErrorReasonLevel::CONTENT_ERROR, tokens), ASTNodeId::NODE_COMMAND_COMMAND);
            }
            std::u16string_view str = commandName.tokens.string();
            const Node::NodePerCommand *currentCommand = nullptr;
            if (!commandName.isError()) [[likely]] {
                bool isBreak = false;
                for (const auto &item: *node.commands) {
                    for (const auto &item2: item.name) {
                        if (str == item2) [[unlikely]] {
                            isBreak = true;
                            break;
                        }
                    }
                    if (isBreak) [[unlikely]] {
                        currentCommand = &item;
                        break;
                    }
                }
            }
            if (currentCommand == nullptr) [[unlikely]] {
                TokensView tokens = tokenReader.collect();
                co_return ASTNode::andNode(node, ASTNode::children(std::move(commandName)), tokens, ErrorReasons::unknownCommand(ErrorReasonLevel::CONTENT_ERROR, tokens, str), ASTNodeId::NODE_COMMAND_COMMAND);
            }
            ASTNode usage = co_await parseNode(*currentCommand, tokenReader);
            co_return ASTNode::andNode(node, ASTNode::children(std::move(commandName), std::move(usage)),
                                       tokenReader.collect(), nullptr, ASTNodeId::NODE_COMMAND_COMMAND);
        }
    };

    template<>
    struct Parser<Node::NodeCommandName> {
        static ASTNode getASTNode(const Node::NodeCommandName &node, TokenReader &tokenReader) {
            return tokenReader.readStringASTNode(node);
        }
    };

    template<>
    struct Parser<Node::NodeIntegerWithUnit> {
        static ParseTask getASTNode(const Node::NodeIntegerWithUnit &node, TokenReader &tokenReader) {
            co_return wrapChild(node, co_await parseNode(node.nodeIntegerMaybeHaveUnit, tokenReader));
        }
    };

    ParseTask getOptionalASTNode(const Node::NodeItem &node,
                                 TokenReader &tokenReader,
                                 std::span<const Node::NodeWithType> childNodes) {
        tokenReader.push();
        std::pmr::vector<ASTNode> childASTNodes(getASTMemoryResource());
        for (const auto &item: childNodes) {
            tokenReader.push();
            tokenReader.push();
            size_t index = tokenReader.indexStack.size();
            ASTNode astNode = co_await parseNode(item, tokenReader);
            debugCheckTokenIndex(item, index, tokenReader);
            bool isError = astNode.isError();
            const TokensView tokens = tokenReader.collect();
            if (isError && tokens.isEmpty()) [[unlikely]] {
                tokenReader.restore();
                break;
            }
            childASTNodes.push_back(std::move(astNode));
            tokenReader.pop();
            if (isError) [[unlikely]] {
                break;
            }
        }
        co_return ASTNode::andNode(node, std::move(childASTNodes), tokenReader.collect());
    }

    template<>
    struct Parser<Node::NodeItem> {
        static ParseTask getASTNode(const Node::NodeItem &node, TokenReader &tokenReader) {
            tokenReader.push();
            ASTNode itemId = co_await parseNode(node.nodeItemId, tokenReader);
            std::u16string_view str = itemId.tokens.string();
            XXH64_hash_t strHash = XXH3_64bits(str.data(), str.size() * sizeof(decltype(str)::value_type));
            std::shared_ptr<NamespaceId> currentItem = nullptr;
            for (const auto &item: *node.itemIds) {
                if (item->fastMatch(strHash) || item->getIdWithNamespace()->fastMatch(strHash)) [[unlikely]] {
                    currentItem = item;
                    break;
                }
            }
            std::pmr::vector<ASTNode> childNodes = ASTNode::children(std::move(itemId));
            Node::NodeWithType nodeData = currentItem == nullptr ? CHelper::Node::NodeItem::nodeAllData : std::static_pointer_cast<ItemId>(currentItem)->getNode();
            if (node.nodeItemType == Node::NodeItemType::ITEM_CLEAR) {
                const std::array options{nodeData, Node::NodeWithType(Node::NodeItem::nodeCount)};
                childNodes.push_back(co_await getOptionalASTNode(node, tokenReader, options));
            } else {
                const std::array<Node::NodeWithType, 3> options{Node::NodeItem::nodeCount, nodeData, node.nodeComponent};
                childNodes.push_back(co_await getOptionalASTNode(node, tokenReader, options));
            }
            co_return ASTNode::andNode(node, std::move(childNodes), tokenReader.collect());
        }
    };

    template<>
    struct Parser<Node::NodeJson> {
        static ParseTask getASTNode(const Node::NodeJson &node, TokenReader &tokenReader) {
            //TODO 原始JSON文本的目标选择器要支持*
            co_return wrapChild(node, co_await parseNode(node.nodeJson, tokenReader));
        }
    };

    template<>
    struct Parser<Node::NodeLF> {
        static ASTNode getASTNode(const Node::NodeLF &node, TokenReader &tokenReader) {
            tokenReader.push();
            tokenReader.skipToLF();
            TokensView tokens = tokenReader.collect();
            std::shared_ptr<ErrorReason> errorReason;
            if (tokens.hasValue()) [[unlikely]] {
                errorReason = ErrorReasons::excess(ErrorReasonLevel::EXCESS, tokens, tokens.string());
            }
            return ASTNode::simpleNode(node, std::move(tokens), std::move(errorReason));
        }
    };

    template<>
    struct Parser<Node::NodeNamespaceId> {
        static ASTNode getASTNode(const Node::NodeNamespaceId &node, TokenReader &tokenReader) {
            // namespace:id
            // 字符串中已经包含冒号，因为冒号不是结束字符
            size_t index = tokenReader.indexStack.size();
            auto result = tokenReader.readStringASTNode(node);
            debugCheckTokenIndex(node, index, tokenReader);
            if (result.tokens.isEmpty()) [[unlikely]] {
                return wrapWithError(node, std::move(result), ErrorReasons::incomplete(ErrorReasonLevel::INCOMPLETE, result.tokens));
            }
            if (!node.ignoreError.value_or(false)) [[unlikely]] {
                const TokensView &tokens = result.tokens;
                std::u16string_view str = tokens.string();
                XXH64_hash_t strHash = XXH3_64bits(str.data(), str.size() * sizeof(decltype(str)::value_type));
                if (!node.containsId(tokenReader.idMatches, strHash)) [[unlikely]] {
                    return wrapWithError(node, std::move(result), ErrorReasons::unknownMeaning(ErrorReasonLevel::INCOMPLETE, tokens, str));
                }
            }
            return result;
        }
    };

    template<>
    struct Parser<Node::NodeNormalId> : Parser<Node::NodeWildcardArgument> {
        static ASTNode getASTNode(const Node::NodeNormalId &node, TokenReader &tokenReader) {
            if (auto wildcard = tryParseWildcard(node, tokenReader, true)) {
                return std::move(*wildcard);
            }
            tokenReader.push();
            size_t index = tokenReader.indexStack.size();
            ASTNode result = node.getNormalIdASTNode(node, tokenReader);
            debugCheckTokenIndex(node, index, tokenReader);
            if (node.allowMissingID) [[unlikely]] {
                if (result.isError()) [[unlikely]] {
                    tokenReader.restore();
                    tokenReader.push();
                    return ASTNode::simpleNode(node, tokenReader.collect());
                }
                tokenReader.pop();
                return result;
            }
            tokenReader.pop();
            if (result.tokens.isEmpty()) [[unlikely]] {
                return wrapWithError(node, std::move(result), ErrorReasons::incomplete(ErrorReasonLevel::INCOMPLETE, result.tokens));
            }
            if (!node.ignoreError.value_or(true)) [[unlikely]] {
                const TokensView &tokens = result.tokens;
                std::u16string_view str = tokens.string();
                XXH64_hash_t strHash = XXH3_64bits(str.data(), str.size() * sizeof(decltype(str)::value_type));
                if (!tokenReader.idMatches.containsId(node.customContents, strHash)) [[unlikely]] {
                    return wrapWithError(node, std::move(result), ErrorReasons::unknownMeaning(ErrorReasonLevel::INCOMPLETE, tokens, str));
                }
            }
            return result;
        }
    };

    template<>
    struct Parser<Node::NodePerCommand> {
        static ParseTask getASTNode(const Node::NodePerCommand &node, TokenReader &tokenReader) {
            std::pmr::vector<ASTNode> childASTNodes(getASTMemoryResource());
            childASTNodes.reserve(node.startNodes.size());
            for (const auto &item: node.startNodes) {
                tokenReader.push();
                size_t index = tokenReader.indexStack.size();
                childASTNodes.push_back(co_await Parser<Node::NodeWrapped>::getASTNodeWithIsMustAfterSpace(*item, tokenReader, true));
                debugCheckTokenIndex(*item, index, tokenReader);
                tokenReader.restore();
            }
            tokenReader.push();
            tokenReader.skipToLF();
            co_return ASTNode::orNode(node, std::move(childASTNodes), tokenReader.collect());
        }
    };

    namespace NodeRelativeFloatType {
        enum NodeRelativeFloatType : uint8_t {
            ABSOLUTE_COORDINATE,
            RELATIVE_WORLD_COORDINATE,
            LOCAL_COORDINATE,
        };
    }// namespace NodeRelativeFloatType

    StackTask<std::pair<NodeRelativeFloatType::NodeRelativeFloatType, ASTNode>>
    getRelativeFloatASTNode(const Node::NodeWithType &node,
                            TokenReader &tokenReader) {
        tokenReader.push();
        std::pmr::vector<ASTNode> childNodes(getASTMemoryResource());
        // 0 - 绝对坐标，1 - 相对坐标，2 - 局部坐标
        NodeRelativeFloatType::NodeRelativeFloatType type;
        tokenReader.push();
        ASTNode preSymbol = co_await parseNode(Node::NodeRelativeFloat::nodePreSymbol, tokenReader);
        if (preSymbol.isError()) [[unlikely]] {
            type = NodeRelativeFloatType::ABSOLUTE_COORDINATE;
            tokenReader.restore();
        } else {
            if (preSymbol.childNodes[1].isError()) [[likely]] {
                type = NodeRelativeFloatType::RELATIVE_WORLD_COORDINATE;
            } else {
                type = NodeRelativeFloatType::LOCAL_COORDINATE;
            }
            tokenReader.pop();
            //空格检测
            if (tokenReader.ready() && tokenReader.peek()->type == TokenType::SPACE) [[unlikely]] {
                childNodes.push_back(std::move(preSymbol));
                co_return {type, ASTNode::andNode(node, std::move(childNodes), tokenReader.collect())};
            }
            // 有前缀且没有在空格处结束时，最终必定保留前缀和数值两个子节点。
            childNodes.reserve(2);
            childNodes.push_back(preSymbol);
        }
        //数值部分
        tokenReader.push();
        ASTNode number = tokenReader.readFloatASTNode(node, ASTNodeId::NODE_RELATIVE_FLOAT_NUMBER);
        std::shared_ptr<ErrorReason> errorReason;
        if (!number.isError()) [[likely]] {
            tokenReader.pop();
        } else if (childNodes.empty()) [[unlikely]] {
            tokenReader.pop();
            const TokensView &tokens = number.tokens;
            errorReason = ErrorReasons::invalidCoordinate(ErrorReasonLevel::TYPE_ERROR, tokens, tokens.string());
        } else {
            tokenReader.restore();
        }
        childNodes.push_back(std::move(number));
        ASTNode result = ASTNode::andNode(node, std::move(childNodes), tokenReader.collect(), std::move(errorReason));
        // 为了获取补全提示，再嵌套一层or节点
        co_return {type, ASTNode::orNode(node, ASTNode::children(std::move(result), std::move(preSymbol)), nullptr)};
    }

    template<>
    struct Parser<Node::NodePosition> {
        static ParseTask getASTNode(const Node::NodePosition &node, TokenReader &tokenReader) {
            tokenReader.push();
            // 0 - 绝对坐标，1 - 相对坐标，2 - 局部坐标
            std::pmr::vector<ASTNode> threeChildNodes(getASTMemoryResource());
            threeChildNodes.reserve(3);
            NodeRelativeFloatType::NodeRelativeFloatType types[3];
            for (NodeRelativeFloatType::NodeRelativeFloatType &type: types) {
                std::pair<NodeRelativeFloatType::NodeRelativeFloatType, ASTNode> childNode = co_await getRelativeFloatASTNode(node, tokenReader);
                if (threeChildNodes.empty() && childNode.second.isError() && !childNode.second.tokens.isEmpty()) {
                    tokenReader.pop();
                    TokensView tokens = childNode.second.tokens;
                    co_return ASTNode::andNode(node, ASTNode::children(std::move(childNode.second)), std::move(tokens), nullptr, ASTNodeId::NODE_POSITION_POSITIONS);
                }
                type = childNode.first;
                threeChildNodes.push_back(std::move(childNode.second));
            }
            //判断有没有错误
            TokensView tokens = tokenReader.collect();
            ASTNode result = ASTNode::andNode(node, std::move(threeChildNodes), std::move(tokens), nullptr, ASTNodeId::NODE_POSITION_POSITIONS);
            if (!result.isError()) [[unlikely]] {
                uint8_t count = 0;
                for (NodeRelativeFloatType::NodeRelativeFloatType item: types) {
                    if (item == NodeRelativeFloatType::LOCAL_COORDINATE) [[unlikely]] {
                        count++;
                    }
                }
                if (count == 1 || count == 2) {
                    TokensView outerTokens = result.tokens;
                    co_return ASTNode::andNode(node, ASTNode::children(std::move(result)), std::move(outerTokens), nullptr, ASTNodeId::NODE_POSITION_POSITIONS_WITH_ERROR);
                }
            }
            co_return result;
        }
    };

    std::shared_ptr<ErrorReason> checkNumber(const TokensView &tokens, std::u16string_view str) {
        if (str.empty()) [[unlikely]] {
            return ErrorReasons::emptyRange(ErrorReasonLevel::CONTENT_ERROR, tokens);
        }
        for (size_t i = 0; i < str.length(); ++i) {
            size_t ch = str[i];
            if ((ch < '0' || ch > '9') && (i != 0 || (ch != '-' && ch != '+'))) [[unlikely]] {
                return ErrorReasons::invalidRange(ErrorReasonLevel::CONTENT_ERROR, tokens);
            }
        }
        return nullptr;
    }

    template<>
    struct Parser<Node::NodeRange> {
        static ASTNode getASTNode(const Node::NodeRange &node, TokenReader &tokenReader) {
            TokensView tokens = tokenReader.readTokenView();
            std::u16string_view str = tokens.string();
            std::shared_ptr<ErrorReason> errorReason;
            size_t index = str.find(u"..");
            if (index == std::u16string::npos) [[likely]] {
                errorReason = checkNumber(tokens, str);
            } else if (index == 0) [[unlikely]] {
                errorReason = checkNumber(tokens, std::u16string_view(str).substr(2));
            } else {
                errorReason = checkNumber(tokens, std::u16string_view(str).substr(0, index));
                if (errorReason == nullptr && index + 2 < str.length()) [[unlikely]] {
                    errorReason = checkNumber(tokens, std::u16string_view(str).substr(index + 2));
                }
            }
            return ASTNode::simpleNode(node, std::move(tokens), std::move(errorReason));
        }
    };

    template<>
    struct Parser<Node::NodeRelativeFloat> {
        static ParseTask getASTNode(const Node::NodeRelativeFloat &node, TokenReader &tokenReader) {
            std::pair<NodeRelativeFloatType::NodeRelativeFloatType, ASTNode> result = co_await getRelativeFloatASTNode(node, tokenReader);
            if (result.second.isError()) [[unlikely]] {
                co_return std::move(result.second);
            }
            if (!node.canUseCaretNotation && result.first == NodeRelativeFloatType::LOCAL_COORDINATE) [[unlikely]] {
                TokensView tokens = result.second.tokens;
                co_return ASTNode::andNode(node, ASTNode::children(std::move(result.second)), std::move(tokens), nullptr, ASTNodeId::NODE_RELATIVE_FLOAT_WITH_ERROR);
            }
            co_return std::move(result.second);
        }
    };

    template<>
    struct Parser<Node::NodeRepeat> {
        static ParseTask getASTNode(const Node::NodeRepeat &node, TokenReader &tokenReader) {
            tokenReader.push();
            std::pmr::vector<ASTNode> childNodes(getASTMemoryResource());
            while (true) {
                //记录本次迭代的起始位置，防止element解析成功但没有消费任何token导致死循环
                const size_t iterationStartIndex = tokenReader.index;
                ASTNode orNode = co_await parseNode(node.nodeElement, tokenReader);
                bool isAstNodeError = orNode.childNodes[0].isError();
                bool isBreakAstNodeError = orNode.childNodes[1].isError();
                //isEnd的查找要在orNode被move之前完成
                bool isEnd = node.repeatData->isEnd[orNode.childNodes[0].whichBest];
                childNodes.push_back(std::move(orNode));
                if (!isBreakAstNodeError || isAstNodeError || (!tokenReader.ready() && isEnd)) [[unlikely]] {
                    co_return ASTNode::andNode(node, std::move(childNodes), tokenReader.collect(), nullptr);
                }
                if (tokenReader.index == iterationStartIndex) [[unlikely]] {
                    //element没有消费任何token，继续循环只会无限重复相同的结果
                    co_return ASTNode::andNode(node, std::move(childNodes), tokenReader.collect(), nullptr);
                }
            }
        }
    };

    template<>
    struct Parser<Node::NodeString> {
        static ASTNode getASTNode(const Node::NodeString &node, TokenReader &tokenReader) {
            if (node.ignoreLater) [[unlikely]] {
                //后面的所有内容都算作这个字符串
                tokenReader.push();
                tokenReader.skipToLF();
                TokensView tokens = tokenReader.collect();
                if (!node.allowMissingString && tokens.isEmpty()) [[unlikely]] {
                    auto errorReason = ErrorReasons::emptyString(ErrorReasonLevel::INCOMPLETE, tokens);
                    return ASTNode::simpleNode(node, std::move(tokens), std::move(errorReason));
                } else {
                    return ASTNode::simpleNode(node, std::move(tokens));
                }
            }
            tokenReader.push();
            ASTNode result = tokenReader.readStringASTNode(node);
            if (node.allowMissingString && result.isError()) [[unlikely]] {
                tokenReader.restore();
                tokenReader.push();
                return ASTNode::simpleNode(node, tokenReader.collect());
            }
            tokenReader.pop();
            if (!node.allowMissingString && result.tokens.isEmpty()) [[unlikely]] {
                return replaceWithError(node, std::move(result), ErrorReasons::emptyString(ErrorReasonLevel::INCOMPLETE, result.tokens));
            }
            if (!node.canContainSpace) [[unlikely]] {
                if (result.tokens.string().find(' ') != std::u16string::npos) [[unlikely]] {
                    return replaceWithError(node, std::move(result), ErrorReasons::stringContainsSpace(ErrorReasonLevel::CONTENT_ERROR, result.tokens));
                }
                return result;
            }
            std::u16string_view str = result.tokens.string();
            if (str.empty() || str[0] != '"') [[likely]] {
                return result;
            }
            auto convertResult = JsonUtil::DecodedStringView(str);
            if (convertResult.errorReason != nullptr) [[unlikely]] {
                convertResult.errorReason->start += result.tokens.startIndex;
                convertResult.errorReason->end += result.tokens.startIndex;
                return replaceWithError(node, std::move(result), std::move(convertResult.errorReason));
            }
            if (!convertResult.isComplete) [[unlikely]] {
                return replaceWithError(node, std::move(result), ErrorReasons::unclosedString(ErrorReasonLevel::CONTENT_ERROR, result.tokens, str));
            }
            return result;
        }
    };

    template<>
    struct Parser<Node::NodeTargetSelector> : Parser<Node::NodeWildcardArgument> {
        static ParseTask getASTNode(const Node::NodeTargetSelector &node, TokenReader &tokenReader) {
            if (auto wildcard = tryParseWildcard(node, tokenReader)) {
                co_return std::move(*wildcard);
            }
            co_return wrapChild(node, co_await parseNode(node.nodeTargetSelector, tokenReader));
        }
    };

    template<>
    struct Parser<Node::NodeText> {
        static ASTNode getASTNode(const Node::NodeText &node, TokenReader &tokenReader) {
            tokenReader.skipSpace();
            size_t index = tokenReader.indexStack.size();
            auto result = node.getTextASTNode(node, tokenReader);
            debugCheckTokenIndex(node, index, tokenReader);
            std::u16string_view str = result.tokens.string();
            if (str != node.data->name) [[unlikely]] {
                if (str.empty()) [[unlikely]] {
                    return wrapWithError(node, std::move(result), ErrorReasons::incomplete(ErrorReasonLevel::CONTENT_ERROR, result.tokens));
                } else {
                    return wrapWithError(node, std::move(result), ErrorReasons::unknownMeaning(ErrorReasonLevel::CONTENT_ERROR, result.tokens, str));
                }
            }
            return result;
        }
    };

    template<>
    struct Parser<Node::NodeAnd> {
        static ParseTask getASTNode(const Node::NodeAnd &node, TokenReader &tokenReader) {
            tokenReader.push();
            std::pmr::vector<ASTNode> childASTNodes(getASTMemoryResource());
            bool isMustAfterSpace = false;
            for (size_t i = 0; i < node.childNodes.size(); ++i) {
                const auto &item = node.childNodes[i];
                if (item.nodeTypeId == Node::NodeTypeId::WRAPPED) {
                    const auto *nodeWrapped = reinterpret_cast<const Node::NodeWrapped *>(item.data);
                    ASTNode childNode = co_await Parser<Node::NodeWrapped>::getASTNodeWithIsMustAfterSpace(*nodeWrapped, tokenReader, isMustAfterSpace);
                    bool isError = childNode.isError();
                    childASTNodes.push_back(std::move(childNode));
                    if (isError) [[unlikely]] {
                        break;
                    }
                    isMustAfterSpace = reinterpret_cast<const Node::NodeSerializable *>(nodeWrapped->innerNode.data)->getIsMustAfterSpace();
                } else {
                    ASTNode childNode = co_await parseNode(item, tokenReader);
                    bool isError = childNode.isError();
                    childASTNodes.push_back(std::move(childNode));
                    if (isError) [[unlikely]] {
                        break;
                    }
                    if (i < node.childNodes.size() - 1 &&
                        node.childNodes[i + 1].nodeTypeId != Node::NodeTypeId::OPTIONAL &&
                        tokenReader.ready() &&
                        tokenReader.peek()->type == TokenType::SPACE) [[unlikely]] {
                        tokenReader.push();
                        tokenReader.skip();
                        TokensView tokens = tokenReader.collect();
                        co_return ASTNode::andNode(node, std::move(childASTNodes), tokenReader.collect(),
                                                   ErrorReasons::unexpectedSpace(ErrorReasonLevel::CONTENT_ERROR, tokens));
                    }
                    isMustAfterSpace = false;
                }
            }
            co_return ASTNode::andNode(node, std::move(childASTNodes), tokenReader.collect());
        }
    };

    template<>
    struct Parser<Node::NodeAny> {
        static ParseTask getASTNode(const Node::NodeAny &node, TokenReader &tokenReader) {
            co_return wrapChild(node, co_await parseNode(node.nodeAny, tokenReader));
        }
    };

    template<>
    struct Parser<Node::NodeEntry> {
        static ParseTask getASTNode(const Node::NodeEntry &node, TokenReader &tokenReader) {
            tokenReader.push();
            auto key = co_await parseNode(node.nodeKey, tokenReader);
            if (key.isError()) [[unlikely]] {
                co_return ASTNode::andNode(node, ASTNode::children(std::move(key)), tokenReader.collect());
            }
            auto separator = co_await parseNode(node.nodeSeparator, tokenReader);
            if (separator.isError()) [[unlikely]] {
                co_return ASTNode::andNode(node, ASTNode::children(std::move(key), std::move(separator)), tokenReader.collect());
            }
            auto value = co_await parseNode(node.nodeValue, tokenReader);
            // 完成解析后才确定一/二/三个子节点，数组仅按实际数量分配一次。
            co_return ASTNode::andNode(node, ASTNode::children(std::move(key), std::move(separator), std::move(value)), tokenReader.collect());
        }
    };

    template<>
    struct Parser<Node::NodeEqualEntry> {
        static ParseTask getASTNode(const Node::NodeEqualEntry &node, TokenReader &tokenReader) {
            tokenReader.push();
            // key
            ASTNode astNodeKey = wrapChild(node, co_await parseNode(node.nodeKey, tokenReader));
            const bool keyIsError = astNodeKey.isError();
            std::u16string_view key = astNodeKey.tokens.string();
            if (keyIsError) [[unlikely]] {
                co_return ASTNode::andNode(node, ASTNode::children(std::move(astNodeKey)), tokenReader.collect());
            }
            auto it = std::ranges::find_if(node.equalDatas, [&key](const auto &t) {
                return t.name == key;
            });
            // = or =!
            ASTNode astNodeSeparator = wrapChild(node, co_await parseNode(
                                                               it == node.equalDatas.end() || it->canUseNotEqual
                                                                       ? Node::NodeWithType(Node::NodeEqualEntry::nodeEqualOrNotEqual)
                                                                       : Node::NodeWithType(Node::NodeEqualEntry::nodeEqual),
                                                               tokenReader));
            const bool separatorIsError = astNodeSeparator.isError();
            if (separatorIsError) [[unlikely]] {
                co_return ASTNode::andNode(node, ASTNode::children(std::move(astNodeKey), std::move(astNodeSeparator)), tokenReader.collect());
            }
            //value
            auto value = co_await parseNode(it == node.equalDatas.end() ? Node::NodeAny::getNodeAny() : it->nodeValue, tokenReader);
            co_return ASTNode::andNode(node, ASTNode::children(std::move(astNodeKey), std::move(astNodeSeparator), std::move(value)), tokenReader.collect());
        }
    };

    template<>
    struct Parser<Node::NodeList> {
        static std::optional<size_t> countChildren(const Node::NodeList &node, const TokenReader &reader) {
            if (node.nodeLeft.nodeTypeId != Node::NodeTypeId::SINGLE_SYMBOL ||
                node.nodeRight.nodeTypeId != Node::NodeTypeId::SINGLE_SYMBOL ||
                node.nodeSeparator.nodeTypeId != Node::NodeTypeId::SINGLE_SYMBOL) return std::nullopt;
            const auto left = static_cast<const Node::NodeSingleSymbol *>(node.nodeLeft.data)->symbol;
            const auto right = static_cast<const Node::NodeSingleSymbol *>(node.nodeRight.data)->symbol;
            const auto separator = static_cast<const Node::NodeSingleSymbol *>(node.nodeSeparator.data)->symbol;
            if (!((left == u'[' && right == u']') || (left == u'{' && right == u'}')) || separator != u',') return std::nullopt;

            // 首项已成功，剩余每个顶层逗号对应分隔符和元素两项，最后是右括号。
            // 引号内的逗号和括号是 STRING token，不参与计数。异常括号或深层嵌套
            // 保留原来的增长路径；不按输入字符数预估容量，也不改变解析游标。
            std::array<char16_t, 32> openings;
            size_t depth = 0, separators = 0;
            const auto &tokens = reader.lexerResult->allTokens;
            for (size_t i = reader.index; i < tokens.size(); ++i) {
                const auto &token = tokens[i];
                if (token.type == TokenType::LF) return std::nullopt;
                if (token.type != TokenType::SYMBOL) continue;
                const auto ch = token.content[0];
                if (depth == 0 && ch == right) return separators * 2 + 3;
                if (ch == u'[' || ch == u'{') {
                    if (depth == openings.size()) return std::nullopt;
                    openings[depth++] = ch;
                } else if (ch == u']' || ch == u'}') {
                    if (depth == 0 || (openings[depth - 1] == u'[' ? ch != u']' : ch != u'}')) return std::nullopt;
                    --depth;
                } else if (depth == 0 && ch == separator) {
                    ++separators;
                }
            }
            return std::nullopt;
        }

        static ParseTask getASTNode(const Node::NodeList &node, TokenReader &tokenReader) {
            //标记整个[...]，在最后进行收集
            tokenReader.push();
            ASTNode left = co_await parseNode(node.nodeLeft, tokenReader);
            if (left.isError()) [[unlikely]] {
                co_return ASTNode::andNode(node, ASTNode::children(std::move(left)), tokenReader.collect());
            }
            std::pmr::vector<ASTNode> childNodes(getASTMemoryResource());
            {
#if CHelperDebug
                size_t startIndex = tokenReader.index;
#endif
                //检测[]中间有没有内容
                auto elementOrRight = co_await parseNode(node.nodeElementOrRight, tokenReader);
                // 两个内置 OR 始终保留 [内容/分隔符, 右括号] 两个分支。
                // 复用右括号分支，避免每个元素重复解析并构造随即丢弃的诊断。
                // 即使内容分支也成功，右括号成功仍应终止列表。
                bool flag = !elementOrRight.childNodes[1].isError() || elementOrRight.isError();
                if (flag) [[unlikely]] {
                    co_return ASTNode::andNode(node, ASTNode::children(std::move(left), std::move(elementOrRight)), tokenReader.collect());
                }
                childNodes.reserve(countChildren(node, tokenReader).value_or(2));
                childNodes.push_back(std::move(left));
                childNodes.push_back(std::move(elementOrRight));
#if CHelperDebug
                if (startIndex == tokenReader.index) [[unlikely]] {
                    SPDLOG_WARN("NodeList has some error");
                    co_return ASTNode::andNode(node, std::move(childNodes), tokenReader.collect());
                }
#endif
            }
            while (true) {
#if CHelperDebug
                size_t startIndex = tokenReader.index;
#endif
                //检测是分隔符还是右括号
                size_t nodeSeparatorOrRightIndex = tokenReader.indexStack.size();
                auto separatorOrRight = co_await parseNode(node.nodeSeparatorOrRight, tokenReader);
                debugCheckTokenIndex(node.nodeSeparatorOrRight, nodeSeparatorOrRightIndex, tokenReader);
                bool flag = !separatorOrRight.childNodes[1].isError() || separatorOrRight.isError();
                childNodes.push_back(std::move(separatorOrRight));
                if (flag) [[unlikely]] {
                    co_return ASTNode::andNode(node, std::move(childNodes), tokenReader.collect());
                }
                //检测是不是元素
                size_t nodeElementIndex = tokenReader.indexStack.size();
                ASTNode element = co_await parseNode(node.nodeElement, tokenReader);
                debugCheckTokenIndex(node.nodeElement, nodeElementIndex, tokenReader);
                flag = element.isError();
                childNodes.push_back(std::move(element));
                if (flag) [[unlikely]] {
                    co_return ASTNode::andNode(node, std::move(childNodes), tokenReader.collect());
                }
#if CHelperDebug
                if (startIndex == tokenReader.index) [[unlikely]] {
                    SPDLOG_WARN("NodeList has some error");
                    co_return ASTNode::andNode(node, std::move(childNodes), tokenReader.collect());
                }
#endif
            }
        }
    };

    template<>
    struct Parser<Node::NodeOr> {
        static ParseTask getASTNode(const Node::NodeOr &node, TokenReader &tokenReader) {
            std::pmr::vector<ASTNode> childASTNodes(getASTMemoryResource());
            // 常见 OR 只有几个分支，终点暂存在栈上；大分支集仍按实际节点数分配。
            // isAttachToEnd 不使用各分支终点，不需要收集它们。
            std::array<size_t, 4> localIndexes;
            std::pmr::vector<size_t> indexes(getASTMemoryResource());
            const bool useLocalIndexes = node.childNodes.size() <= localIndexes.size();
            if (!node.isUseFirst) [[likely]] {
                childASTNodes.reserve(node.childNodes.size());
                if (!node.isAttachToEnd && !useLocalIndexes) indexes.reserve(node.childNodes.size());
            }
            for (const auto &item: node.childNodes) {
                tokenReader.push();
                ASTNode childNode = co_await parseNode(item, tokenReader);
                bool isNodeError = childNode.isError();
                childASTNodes.push_back(std::move(childNode));
                if (!node.isAttachToEnd) {
                    if (useLocalIndexes) localIndexes[childASTNodes.size() - 1] = tokenReader.index;
                    else
                        indexes.push_back(tokenReader.index);
                }
                tokenReader.restore();
                if (node.isUseFirst && !isNodeError) [[unlikely]] {
                    break;
                }
            }
            if (node.isAttachToEnd) [[unlikely]] {
                tokenReader.push();
                tokenReader.skipToLF();
                const TokensView tokens = tokenReader.collect();
                co_return ASTNode::orNode(node, std::move(childASTNodes), tokens, node.defaultErrorReason, node.nodeId);
            } else {
                ASTNode result = ASTNode::orNode(node, std::move(childASTNodes), nullptr, node.defaultErrorReason, node.nodeId);
                tokenReader.index = useLocalIndexes ? localIndexes[result.whichBest] : indexes[result.whichBest];
                co_return result;
            }
        }
    };

    template<>
    struct Parser<Node::NodeSingleSymbol> {
        static ASTNode getASTNode(const Node::NodeSingleSymbol &node, TokenReader &tokenReader) {
            // 直接生成符号诊断，避免先构造通用类型错误的 AST，再用符号错误替换。
            TokensView tokens = tokenReader.readTokenView();
            const Token *token = tokens.isEmpty() ? nullptr : &tokens[0];
            std::shared_ptr<ErrorReason> errorReason;
            if (token == nullptr) [[unlikely]] {
                errorReason = ErrorReasons::requireSymbol(ErrorReasonLevel::INCOMPLETE, tokens, node.symbol);
            } else if (token->type != TokenType::SYMBOL) [[unlikely]] {
                errorReason = ErrorReasons::symbolTypeMismatch(ErrorReasonLevel::TYPE_ERROR, tokens, node.symbol, token->content);
            } else if (token->content.size() != 1 || token->content[0] != node.symbol) [[unlikely]] {
                errorReason = ErrorReasons::symbolContentMismatch(ErrorReasonLevel::CONTENT_ERROR, tokens, node.symbol, token->content);
            }
            return ASTNode::simpleNode(node, std::move(tokens), std::move(errorReason));
        }
    };

    template<>
    struct Parser<Node::NodeOptional> {
        static ParseTask getASTNode(const Node::NodeOptional &node, TokenReader &tokenReader) {
            tokenReader.push();
            tokenReader.skipSpace();
            ASTNode astNode = co_await parseNode(node.optionalNode, tokenReader);
            bool isUseOptionalNode = !astNode.isError();
            if (!isUseOptionalNode) {
                for (const auto &item: astNode.errorReasons) {
                    if (item->start > astNode.tokens.startIndex) {
                        isUseOptionalNode = true;
                        break;
                    }
                }
            }
            if (isUseOptionalNode) {
                co_return ASTNode::andNode(node, ASTNode::children(std::move(astNode)), tokenReader.collect());
            } else {
                tokenReader.restore();
                TokensView tokens(tokenReader.lexerResult, tokenReader.index, tokenReader.index);
                co_return ASTNode::orNode(node, ASTNode::children(ASTNode::simpleNode(node, tokens), std::move(astNode)), tokens);
            }
        }
    };

    template<bool isJson>
    struct Parser<Node::NodeTemplateBoolean<isJson>> {
        static ASTNode getASTNode(const Node::NodeTemplateBoolean<isJson> &node, TokenReader &tokenReader) {
            ASTNode astNode = tokenReader.readStringASTNode(node);
            std::u16string_view str = astNode.tokens.string();
            if (str == u"true" || str == u"false") [[likely]] {
                return astNode;
            }
            return wrapWithError(node, std::move(astNode), ErrorReasons::invalidBoolean(ErrorReasonLevel::CONTENT_ERROR, astNode.tokens, str));
        }
    };

    template<class T, bool isJson>
    struct Parser<Node::NodeTemplateNumber<T, isJson>> {
        static ASTNode getASTNode(const Node::NodeTemplateNumber<T, isJson> &node, TokenReader &tokenReader) {
            if constexpr (std::numeric_limits<T>::is_integer) {
                return tokenReader.readIntegerASTNode(node);
            } else {
                return tokenReader.readFloatASTNode(node);
            }
        }
    };

    template<>
    struct Parser<Node::NodeInteger> : Parser<Node::NodeWildcardArgument> {
        static ASTNode getASTNode(const Node::NodeInteger &node, TokenReader &tokenReader) {
            if (auto wildcard = tryParseWildcard(node, tokenReader)) {
                return std::move(*wildcard);
            }
            return tokenReader.readIntegerASTNode(node);
        }
    };

    ParseTask parseNode(const Node::NodeWithType &node, TokenReader &tokenReader) {
#if CHelperDebug
        //正常情况下data不会为nullptr，未正确初始化的节点应当在CPack加载阶段被拦截，
        //这里是Debug模式下的最后一道防线，防止分发到nullptr的节点数据
        if (node.data == nullptr) [[unlikely]] {
            throw std::runtime_error("node data is null");
        }
#endif
        return Node::dispatchNodeType(node.nodeTypeId, [&]<class NodeType>() -> ParseTask {
            return Parser<NodeType>::getASTNode(*reinterpret_cast<const NodeType *>(node.data), tokenReader);
        });
    }

    ParseTask parseContent(std::u16string_view content, Node::NodeWithType mainNode) {
        ErrorReasonMemoryScope errorMemory;
        InnerLexerScope lexerScope;
        TokenReader tokenReader(lexerScope.lex(content));
        size_t index = tokenReader.indexStack.size();
        auto result = co_await parseNode(mainNode, tokenReader);
        debugCheckTokenIndex(mainNode, index, tokenReader);
        co_return result;
    }

    ASTNode parse(std::u16string_view content, Node::NodeWithType mainNode) {
        return parseContent(content, mainNode).run();
    }

    ASTNode parse(const std::u16string_view content, const CPack &cpack) {
        return parse(content, cpack.mainNode);
    }

}// namespace CHelper::Parser
