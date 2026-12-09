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
#include <bit>
#include <chelper/lexer/Lexer.h>
#include <chelper/node/NodeType.h>
#include <chelper/parser/ErrorReasonFactory.h>
#include <chelper/parser/Parser.h>
#include <chelper/resources/CPack.h>
#include <chelper/util/JsonUtil.h>
#include <chelper/util/Logging.h>
#include <cstddef>
#include <cstdint>
#include <fmt/format.h>
#include <limits>
#include <memory>
#include <memory_resource>
#include <optional>
#include <ranges>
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

        ASTNode wrapChild(const Node::NodeWithType &node, ASTNode &&child,
                          ASTNodeId::ASTNodeId astNodeId = ASTNodeId::NONE) {
            TokensView tokens = child.tokens;
            return ASTNode::andNode(node, ASTNode::children(std::move(child)), std::move(tokens), nullptr, astNodeId);
        }

        template<class NodeType>
        const NodeType &asNode(const Node::NodeWithType &node) {
            return *static_cast<const NodeType *>(node.data);
        }

        struct ParseRequest {
            Node::NodeWithType node;
            bool requireSpace = false;
        };

        struct ParseMachine;
        using StartNode = void (*)(ParseMachine &, ParseRequest);

        // 立即完成的节点只读当前输入并生成结果，无法在 C++ 调用栈上再调度节点。
        struct ParseOutput {
            TokenReader *currentInput;
            std::optional<ASTNode> result;

            explicit ParseOutput(TokenReader &reader) : currentInput(&reader) {}

            TokenReader &reader() const noexcept { return *currentInput; }

            void complete(ASTNode &&node) { result.emplace(std::move(node)); }
        };

        // 同一段直接调用内，每种处理器最多出现一次。只有要回到已活动的
        // 处理器时才交还给循环，并保存这段调用仍需恢复的父节点。
        struct ParseMachine : ParseOutput {
            struct Frame {
                using Resume = void (*)(ParseMachine &, Frame &);

                Node::NodeWithType node;
                Resume resume;
                std::pmr::vector<ASTNode> children{getASTMemoryResource()};
                size_t cursor = 0;
                size_t mark = 0;
                size_t tokenDepth = 0;
                bool requireSpace = false;
            };

            class Frames {
                using Slot = std::optional<Frame>;
                static constexpr size_t firstBlockShift = 5;
                static constexpr size_t firstBlockSize = size_t{1} << firstBlockShift;

                // 分块扩容保持已挂起续帧的地址稳定。
                std::vector<std::unique_ptr<Slot[]>> blocks;
                size_t used = 0;
                size_t capacity = 0;

                Slot &at(size_t index) {
                    const auto block = std::bit_width((index >> firstBlockShift) + 1) - 1;
                    const auto start = (firstBlockSize << block) - firstBlockSize;
                    return blocks[block][index - start];
                }

            public:
                [[nodiscard]] bool empty() const { return used == 0; }

                size_t reservePending(size_t count) {
                    const auto end = used + count;
                    while (end > capacity) {
                        const auto size = capacity + firstBlockSize;
                        blocks.push_back(std::make_unique<Slot[]>(size));
                        capacity += size;
                    }
                    used = end;
                    return end;
                }

                void store(size_t index, std::optional<Frame> &&frame) {
                    if (frame) at(index).emplace(std::move(*frame));
                }

                Slot &back() { return at(used - 1); }

                void pop() { --used; }
            };

            struct InnerInput {
                TokenReader *parent;
                Node::NodeWithType mainNode;
                JsonUtil::DecodedStringView decoded;
                TokensView tokens;
                std::shared_ptr<ErrorReason> error;
                ErrorReasonMemoryScope errorMemory;
                InnerLexerScope lexerScope;
                std::optional<TokenReader> reader;

                InnerInput(TokenReader *parent, Node::NodeWithType mainNode, JsonUtil::DecodedStringView &&decoded,
                           TokensView &&tokens, std::shared_ptr<ErrorReason> &&error)
                    : parent(parent), mainNode(mainNode), decoded(std::move(decoded)), tokens(std::move(tokens)),
                      error(std::move(error)) {}
            };

            const Node::NodeCommand *lastCommandOwner = nullptr;
            const Node::NodePerCommand *lastCommand = nullptr;
            std::u16string_view lastCommandName;
            Frames frames;
            std::vector<ASTNode> saved;
            std::vector<size_t> branchEnds;
            std::vector<Node::NodeWithType> linkedNodes;
            std::vector<std::unique_ptr<InnerInput>> innerInputs;
            ParseRequest request;
            StartNode pending = nullptr;
            std::optional<Frame> *currentFrame = nullptr;
            uint64_t activeTypes = 0;
            size_t nextSuspendedSlot = 0;
            bool resuming = false;

            explicit ParseMachine(TokenReader &reader) : ParseOutput(reader) {}

            ~ParseMachine() {
                // 词法和诊断作用域通过线程局部指针串接，异常时也必须从内向外退出。
                while (!innerInputs.empty()) innerInputs.pop_back();
            }

            void enterInput(Node::NodeWithType node, JsonUtil::DecodedStringView &&decoded, TokensView &&tokens,
                            std::shared_ptr<ErrorReason> &&error) {
                innerInputs.push_back(std::make_unique<InnerInput>(
                        currentInput, node, std::move(decoded), std::move(tokens), std::move(error)));
            }

            void readInput() {
                auto &input = *innerInputs.back();
                currentInput = &input.reader.emplace(input.lexerScope.lex(input.decoded.string()));
                read(input.mainNode);
            }

            std::unique_ptr<InnerInput> leaveInput() {
                auto input = std::move(innerInputs.back());
                innerInputs.pop_back();
                currentInput = input->parent;
                return input;
            }

            Frame &begin(const Node::NodeWithType &node, Frame::Resume resume) {
                return currentFrame->emplace(node, resume);
            }

            // 返回 true 时结果已就绪，否则子节点将在循环中执行。
            bool read(const Node::NodeWithType &node, bool requireSpace = false);

            ASTNode run(const Node::NodeWithType &root);

            void save() { saved.push_back(std::move(*result)); }

            ASTNode take() {
                auto node = std::move(saved.back());
                saved.pop_back();
                return node;
            }

            void finish(ASTNode &&node) {
                currentFrame->reset();
                complete(std::move(node));
            }

            void finishAnd(Frame &frame) {
                finish(ASTNode::andNode(frame.node, std::move(frame.children), reader().collect()));
            }

        private:
            static_assert(Node::NodeTypeId::NodeTypeIdCount <= std::numeric_limits<uint64_t>::digits);

            static uint64_t typeBit(Node::NodeTypeId::NodeTypeId type) {
                return uint64_t{1} << type;
            }

            void startDirectly(StartNode start, ParseRequest next, uint64_t bit);
            void resumeDirectly();
            void continueFrame(std::optional<Frame> &frame);
        };

        std::optional<ASTNode> tryParseWildcard(const Node::NodeWildcardArgument &node, TokenReader &tokenReader,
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

        void startNode(ParseOutput &output, const Node::NodeJsonNull &node) {
            auto &tokenReader = output.reader();
            tokenReader.push();
            auto result = tokenReader.readStringASTNode(node);
            tokenReader.pop();
            std::u16string_view str = result.tokens.string();
            if (str.empty()) [[likely]] {
                return output.complete(wrapWithError(node, std::move(result), ErrorReasons::emptyNull(ErrorReasonLevel::CONTENT_ERROR, result.tokens)));
            } else if (str != u"null") [[likely]] {
                return output.complete(wrapWithError(node, std::move(result), ErrorReasons::invalidNull(ErrorReasonLevel::CONTENT_ERROR, result.tokens, str)));
            }
            output.complete(std::move(result));
        }

        void startNode(ParseOutput &output, const Node::NodeCommandName &node) {
            auto &tokenReader = output.reader();
            output.complete(tokenReader.readStringASTNode(node));
        }

        void startNode(ParseOutput &output, const Node::NodeLF &node) {
            auto &tokenReader = output.reader();
            tokenReader.push();
            tokenReader.skipToLF();
            TokensView tokens = tokenReader.collect();
            std::shared_ptr<ErrorReason> errorReason;
            if (tokens.hasValue()) [[unlikely]] {
                errorReason = ErrorReasons::excess(ErrorReasonLevel::EXCESS, tokens, tokens.string());
            }
            output.complete(ASTNode::simpleNode(node, std::move(tokens), std::move(errorReason)));
        }

        void startNode(ParseOutput &output, const Node::NodeNamespaceId &node) {
            auto &tokenReader = output.reader();
            // namespace:id
            // 字符串中已经包含冒号，因为冒号不是结束字符
            size_t index = tokenReader.indexStack.size();
            auto result = tokenReader.readStringASTNode(node);
            debugCheckTokenIndex(node, index, tokenReader);
            if (result.tokens.isEmpty()) [[unlikely]] {
                return output.complete(wrapWithError(node, std::move(result), ErrorReasons::incomplete(ErrorReasonLevel::INCOMPLETE, result.tokens)));
            }
            if (!node.ignoreError.value_or(false)) [[unlikely]] {
                const TokensView &tokens = result.tokens;
                std::u16string_view str = tokens.string();
                XXH64_hash_t strHash = XXH3_64bits(str.data(), str.size() * sizeof(decltype(str)::value_type));
                if (!node.containsId(tokenReader.idMatches, strHash)) [[unlikely]] {
                    return output.complete(wrapWithError(node, std::move(result), ErrorReasons::unknownMeaning(ErrorReasonLevel::INCOMPLETE, tokens, str)));
                }
            }
            output.complete(std::move(result));
        }

        void startNode(ParseOutput &output, const Node::NodeNormalId &node) {
            auto &tokenReader = output.reader();
            if (auto wildcard = tryParseWildcard(node, tokenReader, true)) {
                return output.complete(std::move(*wildcard));
            }
            tokenReader.push();
            size_t index = tokenReader.indexStack.size();
            ASTNode result = node.getNormalIdASTNode(node, tokenReader);
            debugCheckTokenIndex(node, index, tokenReader);
            if (node.allowMissingID) [[unlikely]] {
                if (result.isError()) [[unlikely]] {
                    tokenReader.restore();
                    tokenReader.push();
                    return output.complete(ASTNode::simpleNode(node, tokenReader.collect()));
                }
                tokenReader.pop();
                return output.complete(std::move(result));
            }
            tokenReader.pop();
            if (result.tokens.isEmpty()) [[unlikely]] {
                return output.complete(wrapWithError(node, std::move(result), ErrorReasons::incomplete(ErrorReasonLevel::INCOMPLETE, result.tokens)));
            }
            if (!node.ignoreError.value_or(true)) [[unlikely]] {
                const TokensView &tokens = result.tokens;
                std::u16string_view str = tokens.string();
                XXH64_hash_t strHash = XXH3_64bits(str.data(), str.size() * sizeof(decltype(str)::value_type));
                if (!tokenReader.idMatches.containsId(node.customContents, strHash)) [[unlikely]] {
                    return output.complete(wrapWithError(node, std::move(result), ErrorReasons::unknownMeaning(ErrorReasonLevel::INCOMPLETE, tokens, str)));
                }
            }
            output.complete(std::move(result));
        }

        namespace NodeRelativeFloatType {
            enum NodeRelativeFloatType : uint8_t {
                ABSOLUTE_COORDINATE,
                RELATIVE_WORLD_COORDINATE,
                LOCAL_COORDINATE,
            };
        }// namespace NodeRelativeFloatType

        std::pair<NodeRelativeFloatType::NodeRelativeFloatType, ASTNode>
        finishRelativeFloat(const Node::NodeWithType &node, TokenReader &tokenReader, ASTNode &&preSymbol) {
            std::pmr::vector<ASTNode> childNodes(getASTMemoryResource());
            NodeRelativeFloatType::NodeRelativeFloatType type;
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
                    return {type, ASTNode::andNode(node, std::move(childNodes), tokenReader.collect())};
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
            return {type, ASTNode::orNode(node, ASTNode::children(std::move(result), std::move(preSymbol)), nullptr)};
        }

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

        void startNode(ParseOutput &output, const Node::NodeRange &node) {
            auto &tokenReader = output.reader();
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
            output.complete(ASTNode::simpleNode(node, std::move(tokens), std::move(errorReason)));
        }

        void startNode(ParseOutput &output, const Node::NodeString &node) {
            auto &tokenReader = output.reader();
            if (node.ignoreLater) [[unlikely]] {
                //后面的所有内容都算作这个字符串
                tokenReader.push();
                tokenReader.skipToLF();
                TokensView tokens = tokenReader.collect();
                if (!node.allowMissingString && tokens.isEmpty()) [[unlikely]] {
                    auto errorReason = ErrorReasons::emptyString(ErrorReasonLevel::INCOMPLETE, tokens);
                    return output.complete(ASTNode::simpleNode(node, std::move(tokens), std::move(errorReason)));
                } else {
                    return output.complete(ASTNode::simpleNode(node, std::move(tokens)));
                }
            }
            tokenReader.push();
            ASTNode result = tokenReader.readStringASTNode(node);
            if (node.allowMissingString && result.isError()) [[unlikely]] {
                tokenReader.restore();
                tokenReader.push();
                return output.complete(ASTNode::simpleNode(node, tokenReader.collect()));
            }
            tokenReader.pop();
            if (!node.allowMissingString && result.tokens.isEmpty()) [[unlikely]] {
                return output.complete(replaceWithError(node, std::move(result), ErrorReasons::emptyString(ErrorReasonLevel::INCOMPLETE, result.tokens)));
            }
            if (!node.canContainSpace) [[unlikely]] {
                if (result.tokens.string().find(' ') != std::u16string::npos) [[unlikely]] {
                    return output.complete(replaceWithError(node, std::move(result), ErrorReasons::stringContainsSpace(ErrorReasonLevel::CONTENT_ERROR, result.tokens)));
                }
                return output.complete(std::move(result));
            }
            std::u16string_view str = result.tokens.string();
            if (str.empty() || str[0] != '"') [[likely]] {
                return output.complete(std::move(result));
            }
            auto convertResult = JsonUtil::DecodedStringView(str);
            if (convertResult.errorReason != nullptr) [[unlikely]] {
                convertResult.errorReason->start += result.tokens.startIndex;
                convertResult.errorReason->end += result.tokens.startIndex;
                return output.complete(replaceWithError(node, std::move(result), std::move(convertResult.errorReason)));
            }
            if (!convertResult.isComplete) [[unlikely]] {
                return output.complete(replaceWithError(node, std::move(result), ErrorReasons::unclosedString(ErrorReasonLevel::CONTENT_ERROR, result.tokens, str)));
            }
            output.complete(std::move(result));
        }

        void startNode(ParseOutput &output, const Node::NodeText &node) {
            auto &tokenReader = output.reader();
            tokenReader.skipSpace();
            size_t index = tokenReader.indexStack.size();
            auto result = node.getTextASTNode(node, tokenReader);
            debugCheckTokenIndex(node, index, tokenReader);
            std::u16string_view str = result.tokens.string();
            if (str != node.data->name) [[unlikely]] {
                if (str.empty()) [[unlikely]] {
                    return output.complete(wrapWithError(node, std::move(result), ErrorReasons::incomplete(ErrorReasonLevel::CONTENT_ERROR, result.tokens)));
                } else {
                    return output.complete(wrapWithError(node, std::move(result), ErrorReasons::unknownMeaning(ErrorReasonLevel::CONTENT_ERROR, result.tokens, str)));
                }
            }
            output.complete(std::move(result));
        }

        void startNode(ParseOutput &output, const Node::NodeSingleSymbol &node) {
            auto &tokenReader = output.reader();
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
            output.complete(ASTNode::simpleNode(node, std::move(tokens), std::move(errorReason)));
        }

        template<bool isJson>
        void startNode(ParseOutput &output, const Node::NodeTemplateBoolean<isJson> &node) {
            auto &tokenReader = output.reader();
            ASTNode astNode = tokenReader.readStringASTNode(node);
            std::u16string_view str = astNode.tokens.string();
            if (str == u"true" || str == u"false") [[likely]] {
                return output.complete(std::move(astNode));
            }
            output.complete(wrapWithError(node, std::move(astNode), ErrorReasons::invalidBoolean(ErrorReasonLevel::CONTENT_ERROR, astNode.tokens, str)));
        }

        template<class T, bool isJson>
        void startNode(ParseOutput &output, const Node::NodeTemplateNumber<T, isJson> &node) {
            auto &tokenReader = output.reader();
            if constexpr (std::numeric_limits<T>::is_integer) {
                return output.complete(tokenReader.readIntegerASTNode(node));
            } else {
                return output.complete(tokenReader.readFloatASTNode(node));
            }
        }

        void startNode(ParseOutput &output, const Node::NodeInteger &node) {
            auto &tokenReader = output.reader();
            if (auto wildcard = tryParseWildcard(node, tokenReader)) {
                return output.complete(std::move(*wildcard));
            }
            output.complete(tokenReader.readIntegerASTNode(node));
        }

        std::optional<size_t> countListChildren(const Node::NodeList &node, const TokenReader &reader) {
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

        using Frame = ParseMachine::Frame;

        void nextWrappedBranch(ParseMachine &m, Frame &frame);

        void resumeWrappedBranch(ParseMachine &m, Frame &frame) {
            frame.children.push_back(std::move(*m.result));
            m.reader().restore();
            nextWrappedBranch(m, frame);
        }

        void nextWrappedBranch(ParseMachine &m, Frame &frame) {
            const auto &node = asNode<Node::NodeWrapped>(frame.node);
            if (frame.children.size() == node.nextNodes.size()) {
                auto current = m.take();
                m.reader().push();
                m.reader().skipToLF();
                auto branches = ASTNode::orNode(node, std::move(frame.children), m.reader().collect());
                m.finish(ASTNode::andNode(node, ASTNode::children(std::move(current), std::move(branches)), m.reader().collect()));
                return;
            }
            m.reader().push();
            m.read(*node.nextNodes[frame.children.size()], frame.requireSpace);
        }

        void resumeWrappedValue(ParseMachine &m, Frame &frame) {
            const auto &node = asNode<Node::NodeWrapped>(frame.node);
            debugCheckTokenIndex(node.innerNode, frame.tokenDepth, m.reader());
            if (m.result->isError() || node.nextNodes.empty()) {
                m.finish(ASTNode::andNode(node, ASTNode::children(std::move(*m.result)), m.reader().collect()));
                return;
            }
            m.save();
            frame.children.reserve(node.nextNodes.size());
            frame.resume = resumeWrappedBranch;
            nextWrappedBranch(m, frame);
        }

        bool consumeWrappedSpace(const Node::NodeWrapped &node, TokenReader &reader, bool required) {
            return !required || node.innerNode.nodeTypeId == Node::NodeTypeId::LF ||
                   node.innerNode.nodeTypeId == Node::NodeTypeId::REPEAT || reader.skipSpace() != 0;
        }

        ASTNode missingWrappedSpace(const Node::NodeWrapped &node, TokenReader &reader) {
            TokensView tokens(reader.lexerResult, reader.index, reader.index);
            auto error = ErrorReasons::requireSpace(ErrorReasonLevel::REQUIRE_SPACE, tokens);
            return ASTNode::simpleNode(node, std::move(tokens), std::move(error));
        }

        void startNode(ParseMachine &m, const Node::NodeWrapped &node, bool requireSpace) {
            const bool requireSpaceAfter = node.getNodeSerializable().getIsMustAfterSpace();
            if (!consumeWrappedSpace(node, m.reader(), requireSpace || requireSpaceAfter)) {
                m.complete(missingWrappedSpace(node, m.reader()));
                return;
            }
            m.reader().push();
            const auto expectedDepth = m.reader().indexStack.size();
            if (m.read(node.innerNode)) {
                debugCheckTokenIndex(node.innerNode, expectedDepth, m.reader());
                if (m.result->isError() || node.nextNodes.empty()) {
                    m.complete(ASTNode::andNode(node, ASTNode::children(std::move(*m.result)), m.reader().collect()));
                    return;
                }
                m.save();
                auto &frame = m.begin(node, resumeWrappedBranch);
                frame.requireSpace = requireSpaceAfter;
                frame.children.reserve(node.nextNodes.size());
                nextWrappedBranch(m, frame);
                return;
            }
            auto &frame = m.begin(node, resumeWrappedValue);
            frame.requireSpace = requireSpaceAfter;
            frame.tokenDepth = expectedDepth;
        }

        void resumeCommand(ParseMachine &m, Frame &frame) {
            auto name = m.take();
            m.finish(ASTNode::andNode(frame.node, ASTNode::children(std::move(name), std::move(*m.result)),
                                      m.reader().collect(), nullptr, ASTNodeId::NODE_COMMAND_COMMAND));
        }

        void startNode(ParseMachine &m, const Node::NodeCommand &node) {
            auto &reader = m.reader();
            reader.push();
            const size_t start = reader.index;
            reader.skipSpace();
            const Token *token = reader.peek();
            // 命令前缀可省略；该符号的诊断和 AST 原本只用于决定是否回退。
            if (token != nullptr && token->type == TokenType::SYMBOL &&
                token->content.size() == 1 && token->content.front() == Node::NodeCommand::nodeCommandStart.symbol) {
                reader.skip();
            } else {
                reader.index = start;
            }
            auto name = reader.readStringASTNode(node, ASTNodeId::NODE_COMMAND_COMMAND_NAME);
            if (name.tokens.isEmpty()) {
                auto tokens = reader.collect();
                auto error = ErrorReasons::emptyCommandName(ErrorReasonLevel::CONTENT_ERROR, tokens);
                m.complete(ASTNode::andNode(node, ASTNode::children(std::move(name)), std::move(tokens),
                                            std::move(error), ASTNodeId::NODE_COMMAND_COMMAND));
                return;
            }

            const auto text = name.tokens.string();
            const Node::NodePerCommand *usage = nullptr;
            if (!name.isError()) {
                if (m.lastCommandOwner == &node && m.lastCommandName == text) {
                    usage = m.lastCommand;
                } else {
                    for (const auto &command: *node.commands) {
                        const auto found = std::ranges::find(command.name, text);
                        if (found != command.name.end()) {
                            m.lastCommandOwner = &node;
                            m.lastCommandName = *found;
                            m.lastCommand = usage = &command;
                            break;
                        }
                    }
                }
            }
            if (usage != nullptr) {
                m.saved.push_back(std::move(name));
                m.begin(node, resumeCommand);
                m.read(*usage);
                return;
            }
            auto tokens = reader.collect();
            auto error = ErrorReasons::unknownCommand(ErrorReasonLevel::CONTENT_ERROR, tokens, text);
            m.complete(ASTNode::andNode(node, ASTNode::children(std::move(name)), std::move(tokens),
                                        std::move(error), ASTNodeId::NODE_COMMAND_COMMAND));
        }

        void nextCommandVariant(ParseMachine &m, Frame &frame);

        void resumeCommandVariant(ParseMachine &m, Frame &frame) {
            const auto &node = asNode<Node::NodePerCommand>(frame.node);
            debugCheckTokenIndex(*node.startNodes[frame.children.size()], frame.tokenDepth, m.reader());
            frame.children.push_back(std::move(*m.result));
            m.reader().restore();
            nextCommandVariant(m, frame);
        }

        void nextCommandVariant(ParseMachine &m, Frame &frame) {
            const auto &node = asNode<Node::NodePerCommand>(frame.node);
            if (frame.children.size() == node.startNodes.size()) {
                m.reader().push();
                m.reader().skipToLF();
                m.finish(ASTNode::orNode(node, std::move(frame.children), m.reader().collect()));
                return;
            }
            m.reader().push();
            frame.tokenDepth = m.reader().indexStack.size();
            m.read(*node.startNodes[frame.children.size()], true);
        }

        void startNode(ParseMachine &m, const Node::NodePerCommand &node) {
            auto &frame = m.begin(node, resumeCommandVariant);
            frame.children.reserve(node.startNodes.size());
            nextCommandVariant(m, frame);
        }

        void resumeRepeat(ParseMachine &m, Frame &frame) {
            const auto &node = asNode<Node::NodeRepeat>(frame.node);
            const auto &branches = m.result->childNodes;
            const bool isEnd = node.repeatData->isEnd[branches[0].whichBest];
            const bool done = !branches[1].isError() || branches[0].isError() ||
                              (!m.reader().ready() && isEnd) || m.reader().index == frame.cursor;
            frame.children.push_back(std::move(*m.result));
            if (done) {
                m.finishAnd(frame);
                return;
            }
            frame.cursor = m.reader().index;
            m.read(node.nodeElement);
        }

        void startNode(ParseMachine &m, const Node::NodeRepeat &node) {
            m.reader().push();
            m.begin(node, resumeRepeat).cursor = m.reader().index;
            m.read(node.nodeElement);
        }

        void resumeAnd(ParseMachine &m, Frame &frame) {
            const auto &node = asNode<Node::NodeAnd>(frame.node);
            const bool error = m.result->isError();
            frame.children.push_back(std::move(*m.result));
            if (error) {
                m.finishAnd(frame);
                return;
            }
            const auto &item = node.childNodes[frame.children.size() - 1];
            if (item.nodeTypeId == Node::NodeTypeId::WRAPPED) {
                frame.requireSpace = asNode<Node::NodeWrapped>(item).getNodeSerializable().getIsMustAfterSpace();
            } else {
                if (frame.children.size() < node.childNodes.size() &&
                    node.childNodes[frame.children.size()].nodeTypeId != Node::NodeTypeId::OPTIONAL &&
                    m.reader().ready() && m.reader().peek()->type == TokenType::SPACE) {
                    m.reader().push();
                    m.reader().skip();
                    auto tokens = m.reader().collect();
                    m.finish(ASTNode::andNode(node, std::move(frame.children), m.reader().collect(),
                                              ErrorReasons::unexpectedSpace(ErrorReasonLevel::CONTENT_ERROR, tokens)));
                    return;
                }
                frame.requireSpace = false;
            }
            if (frame.children.size() < node.childNodes.size()) {
                m.read(node.childNodes[frame.children.size()], frame.requireSpace);
            } else {
                m.finishAnd(frame);
            }
        }

        void startNode(ParseMachine &m, const Node::NodeAnd &node) {
            m.reader().push();
            if (node.childNodes.empty()) {
                m.complete(ASTNode::andNode(node, ASTNode::children(), m.reader().collect()));
                return;
            }
            const auto &first = node.childNodes.front();
            if (m.read(first)) {
                // 首个子节点当场失败时，直接结束当前分支并保留原诊断。
                if (m.result->isError()) {
                    m.complete(ASTNode::andNode(node, ASTNode::children(std::move(*m.result)), m.reader().collect()));
                    return;
                }
                auto &frame = m.begin(node, resumeAnd);
                resumeAnd(m, frame);
            } else {
                m.begin(node, resumeAnd);
            }
        }

        bool addOrBranch(ParseMachine &m, const Node::NodeOr &node, std::pmr::vector<ASTNode> &children) {
            const bool accepted = node.isUseFirst && !m.result->isError();
            children.push_back(std::move(*m.result));
            if (!node.isAttachToEnd) m.branchEnds.push_back(m.reader().index);
            m.reader().restore();
            return !accepted && children.size() < node.childNodes.size();
        }

        template<class Reader>
        bool usesWordReader(const Reader &reader) {
            const auto target = reader.template target<decltype(&TokenReader::readWordASTNode)>();
            return target != nullptr && *target == &TokenReader::readWordASTNode;
        }

        bool rejectsLeadingWord(const Node::NodeWithType &first, const TokensView &word, XXH64_hash_t hash,
                                TokenReader &reader) {
            if (first.nodeTypeId == Node::NodeTypeId::TEXT) {
                const auto &literal = asNode<Node::NodeText>(first);
                return usesWordReader(literal.getTextASTNode) && literal.data->name != word.string();
            }
            if (first.nodeTypeId == Node::NodeTypeId::NORMAL_ID) {
                const auto &id = asNode<Node::NodeNormalId>(first);
                return !id.wildcard && !id.allowMissingID && !id.ignoreError.value_or(true) &&
                       usesWordReader(id.getNormalIdASTNode) && !reader.idMatches.containsId(id.customContents, hash);
            }
            return false;
        }

        // 将失败 AST 的临时对象留在首词预判路径，普通 OR 无需为它们预留栈空间。
#if defined(_MSC_VER)
        __declspec(noinline)
#elif defined(__GNUC__)
        __attribute__((noinline))
#endif
        bool rejectWordAlternative(TokenReader &reader, const Node::NodeWithType &candidate, const TokensView &word,
                                   XXH64_hash_t hash, std::pmr::vector<ASTNode> &children) {
            if (candidate.nodeTypeId != Node::NodeTypeId::AND) return false;
            const auto &sequence = asNode<Node::NodeAnd>(candidate);
            if (sequence.childNodes.empty() || sequence.childNodes.front().nodeTypeId != Node::NodeTypeId::WRAPPED) return false;
            const auto &wrapper = asNode<Node::NodeWrapped>(sequence.childNodes.front());
            const bool afterSpace = wrapper.getNodeSerializable().getIsMustAfterSpace();
            // NORMAL_ID 的普通读词器依赖 Wrapped 消费空格，而 TEXT 会自行跳过空格。
            if (wrapper.innerNode.nodeTypeId == Node::NodeTypeId::NORMAL_ID && !afterSpace) return false;
            if (!rejectsLeadingWord(wrapper.innerNode, word, hash, reader)) return false;

            // 首词失败时，Wrapped 和 AND 都会立即结束。保留原子树与 token 范围，供补全和诊断访问。
            auto wordNode = ASTNode::simpleNode(wrapper.innerNode, word);
            const auto level = wrapper.innerNode.nodeTypeId == Node::NodeTypeId::NORMAL_ID
                                       ? ErrorReasonLevel::INCOMPLETE
                                       : ErrorReasonLevel::CONTENT_ERROR;
            auto mismatch = wrapWithError(wrapper.innerNode, std::move(wordNode),
                                          ErrorReasons::unknownMeaning(level, word, word.string()));
            const auto start = reader.index;
            const auto wrapperStart = afterSpace ? word.start : start;
            auto wrapped = ASTNode::andNode(wrapper, ASTNode::children(std::move(mismatch)), {word.lexerResult, wrapperStart, word.end});
            children.push_back(ASTNode::andNode(sequence, ASTNode::children(std::move(wrapped)), {word.lexerResult, start, word.end}));
            return true;
        }

        // 连续处理立即得到结果的分支，遇到仍需解析的复合子节点时才返回解析循环。
        template<class Reject>
        bool readOrBranches(ParseMachine &m, const Node::NodeOr &node, std::pmr::vector<ASTNode> &children, Reject reject) {
            for (;;) {
                const auto &candidate = node.childNodes[children.size()];
                if (reject(candidate)) {
                    if (children.size() == node.childNodes.size()) return true;
                    continue;
                }
                m.reader().push();
                if (!m.read(candidate)) return false;
                if (!addOrBranch(m, node, children)) return true;
            }
        }

        bool readOrBranches(ParseMachine &m, const Node::NodeOr &node, std::pmr::vector<ASTNode> &children) {
            if (node.wordAlternatives) {
                const auto word = m.reader().peekWord();
                // 缺少空格和空输入的诊断仍由原处理器决定。
                if (word.hasValue() && word.start != m.reader().index) {
                    const auto text = word.string();
                    const auto hash = XXH3_64bits(text.data(), text.size() * sizeof(char16_t));
                    return readOrBranches(m, node, children, [&](const auto &candidate) {
                        if (!rejectWordAlternative(m.reader(), candidate, word, hash, children)) return false;
                        if (!node.isAttachToEnd) m.branchEnds.push_back(word.end);
                        return true;
                    });
                }
            }
            return readOrBranches(m, node, children, [](const auto &) { return false; });
        }

        ASTNode makeOrResult(ParseMachine &m, const Node::NodeOr &node, std::pmr::vector<ASTNode> &&children, size_t mark) {
            if (node.isAttachToEnd) {
                m.reader().push();
                m.reader().skipToLF();
                const auto tokens = m.reader().collect();
                return ASTNode::orNode(node, std::move(children), tokens, node.defaultErrorReason, node.nodeId);
            }
            auto result = ASTNode::orNode(node, std::move(children), nullptr, node.defaultErrorReason, node.nodeId);
            m.reader().index = m.branchEnds[mark + result.whichBest];
            m.branchEnds.resize(mark);
            return result;
        }

        void resumeOr(ParseMachine &m, Frame &frame) {
            const auto &node = asNode<Node::NodeOr>(frame.node);
            if (!addOrBranch(m, node, frame.children) || readOrBranches(m, node, frame.children)) {
                m.finish(makeOrResult(m, node, std::move(frame.children), frame.mark));
            }
        }

        ASTNode makeSingleOrResult(ParseMachine &m, const Node::NodeOr &node) {
            auto child = ASTNode::children(std::move(*m.result));
            if (node.isAttachToEnd) {
                m.reader().restore();
                m.reader().push();
                m.reader().skipToLF();
                const auto tokens = m.reader().collect();
                return ASTNode::orNode(node, std::move(child), tokens, node.defaultErrorReason, node.nodeId);
            }
            m.reader().pop();
            return ASTNode::orNode(node, std::move(child), nullptr, node.defaultErrorReason, node.nodeId);
        }

        void resumeSingleOr(ParseMachine &m, Frame &frame) {
            m.finish(makeSingleOrResult(m, asNode<Node::NodeOr>(frame.node)));
        }

        void startNode(ParseMachine &m, const Node::NodeOr &node) {
#if CHelperDebug
            if (node.childNodes.empty()) [[unlikely]]
                throw std::runtime_error("OR node must have at least one child node");
#endif
            if (node.childNodes.size() == 1) {
                m.reader().push();
                if (m.read(node.childNodes.front())) {
                    m.complete(makeSingleOrResult(m, node));
                } else {
                    m.begin(node, resumeSingleOr);
                }
                return;
            }
            const auto mark = m.branchEnds.size();
            auto children = ASTNode::children();
            if (!node.isUseFirst) children.reserve(node.childNodes.size());
            if (readOrBranches(m, node, children)) {
                m.complete(makeOrResult(m, node, std::move(children), mark));
            } else {
                auto &frame = m.begin(node, resumeOr);
                frame.mark = mark;
                frame.children = std::move(children);
            }
        }

        void resumeListSeparator(ParseMachine &m, Frame &frame);

        void readListSeparator(ParseMachine &m, Frame &frame) {
            const auto &node = asNode<Node::NodeList>(frame.node);
            frame.cursor = m.reader().index;
            frame.tokenDepth = m.reader().indexStack.size();
            frame.resume = resumeListSeparator;
            m.read(node.nodeSeparatorOrRight);
        }

        bool madeListProgress([[maybe_unused]] const ParseMachine &m, [[maybe_unused]] const Frame &frame) {
#if CHelperDebug
            if (m.reader().index == frame.cursor) [[unlikely]] {
                SPDLOG_WARN("NodeList has some error");
                return false;
            }
#endif
            return true;
        }

        void resumeListElement(ParseMachine &m, Frame &frame) {
            const auto &node = asNode<Node::NodeList>(frame.node);
            debugCheckTokenIndex(node.nodeElement, frame.tokenDepth, m.reader());
            const bool error = m.result->isError();
            frame.children.push_back(std::move(*m.result));
            if (error || !madeListProgress(m, frame)) {
                m.finishAnd(frame);
            } else {
                readListSeparator(m, frame);
            }
        }

        // 两个内置 OR 都保留 [元素或分隔符, 右括号] 的顺序。
        bool listEnds(const ASTNode &result) {
            return !result.childNodes[1].isError() || result.isError();
        }

        void resumeListSeparator(ParseMachine &m, Frame &frame) {
            const auto &node = asNode<Node::NodeList>(frame.node);
            debugCheckTokenIndex(node.nodeSeparatorOrRight, frame.tokenDepth, m.reader());
            const bool ended = listEnds(*m.result);
            frame.children.push_back(std::move(*m.result));
            if (ended) {
                m.finishAnd(frame);
            } else {
                frame.tokenDepth = m.reader().indexStack.size();
                frame.resume = resumeListElement;
                m.read(node.nodeElement);
            }
        }

        void resumeListFirst(ParseMachine &m, Frame &frame) {
            auto left = m.take();
            if (listEnds(*m.result)) {
                m.finish(ASTNode::andNode(frame.node, ASTNode::children(std::move(left), std::move(*m.result)), m.reader().collect()));
                return;
            }
            const auto &node = asNode<Node::NodeList>(frame.node);
            frame.children.reserve(countListChildren(node, m.reader()).value_or(2));
            frame.children.push_back(std::move(left));
            frame.children.push_back(std::move(*m.result));
            if (!madeListProgress(m, frame)) {
                m.finishAnd(frame);
            } else {
                readListSeparator(m, frame);
            }
        }

        void resumeListLeft(ParseMachine &m, Frame &frame) {
            if (m.result->isError()) {
                m.finish(ASTNode::andNode(frame.node, ASTNode::children(std::move(*m.result)), m.reader().collect()));
                return;
            }
            m.save();
            frame.cursor = m.reader().index;
            frame.resume = resumeListFirst;
            m.read(asNode<Node::NodeList>(frame.node).nodeElementOrRight);
        }

        void startNode(ParseMachine &m, const Node::NodeList &node) {
            m.reader().push();
            m.begin(node, resumeListLeft);
            m.read(node.nodeLeft);
        }

        void resumeWrapper(ParseMachine &m, Frame &frame) {
            m.finish(wrapChild(frame.node, std::move(*m.result)));
        }

        void startWrapper(ParseMachine &m, const Node::NodeWithType &wrapper, const Node::NodeWithType &child) {
            if (m.read(child)) {
                m.complete(wrapChild(wrapper, std::move(*m.result)));
            } else {
                m.begin(wrapper, resumeWrapper);
            }
        }

        void startNode(ParseMachine &m, const Node::NodeJsonElement &node) {
            startWrapper(m, node, node.start);
        }

        void startNode(ParseMachine &m, const Node::NodeJsonObject &node) {
            startWrapper(m, node, node.nodeList);
        }

        void startNode(ParseMachine &m, const Node::NodeJson &node) {
            startWrapper(m, node, node.nodeJson);
        }

        void startNode(ParseMachine &m, const Node::NodeIntegerWithUnit &node) {
            startWrapper(m, node, node.nodeIntegerMaybeHaveUnit);
        }

        void startNode(ParseMachine &m, const Node::NodeAny &node) {
            startWrapper(m, node, node.nodeAny);
        }

        void startNode(ParseMachine &m, const Node::NodeTargetSelector &node) {
            if (auto wildcard = tryParseWildcard(node, m.reader())) {
                m.complete(std::move(*wildcard));
                return;
            }
            startWrapper(m, node, node.nodeTargetSelector);
        }

        void resumeUnspecifiedJsonList(ParseMachine &m, Frame &frame) {
            m.finish(wrapChild(frame.node, std::move(*m.result), ASTNodeId::NODE_JSON_ALL_LIST));
        }

        void resumeJsonListFallback(ParseMachine &m, Frame &frame) {
            auto fallback = wrapChild(frame.node, std::move(*m.result), ASTNodeId::NODE_JSON_ALL_LIST);
            auto specified = m.take();
            size_t end = m.reader().index;
            m.reader().restore();
            m.reader().push();
            m.reader().index = end;
            m.finish(ASTNode::orNode(frame.node, ASTNode::children(std::move(specified), std::move(fallback)), m.reader().collect()));
        }

        void resumeSpecifiedJsonList(ParseMachine &m, Frame &frame) {
            if (!m.result->isError()) {
                m.finish(ASTNode::andNode(frame.node, ASTNode::children(std::move(*m.result)), m.reader().collect()));
                return;
            }
            m.save();
            m.reader().restore();
            m.reader().push();
            frame.resume = resumeJsonListFallback;
            m.read(Node::NodeJsonList::nodeAllList);
        }

        void startNode(ParseMachine &m, const Node::NodeJsonList &node) {
            if (node.nodeList.has_value()) {
                m.reader().push();
                m.begin(node, resumeSpecifiedJsonList);
                m.read(*node.nodeList);
            } else {
                m.begin(node, resumeUnspecifiedJsonList);
                m.read(Node::NodeJsonList::nodeAllList);
            }
        }

        const Node::NodeEntry &entryFor(const Node::NodeWithType &node) {
            if (node.nodeTypeId == Node::NodeTypeId::ENTRY) return asNode<Node::NodeEntry>(node);
            const auto &json = asNode<Node::NodeJsonEntry>(node);
            return json.nodeEntry.has_value() ? *json.nodeEntry : Node::NodeJsonEntry::nodeAllEntry;
        }

        void finishEntry(ParseMachine &m, Frame &frame, std::pmr::vector<ASTNode> children) {
            auto entry = ASTNode::andNode(entryFor(frame.node), std::move(children), m.reader().collect());
            if (frame.node.nodeTypeId == Node::NodeTypeId::JSON_ENTRY) {
                m.finish(wrapChild(frame.node, std::move(entry)));
            } else {
                m.finish(std::move(entry));
            }
        }

        void resumeEntryValue(ParseMachine &m, Frame &frame) {
            auto separator = m.take();
            auto key = m.take();
            finishEntry(m, frame, ASTNode::children(std::move(key), std::move(separator), std::move(*m.result)));
        }

        void resumeEntrySeparator(ParseMachine &m, Frame &frame) {
            if (m.result->isError()) {
                finishEntry(m, frame, ASTNode::children(m.take(), std::move(*m.result)));
                return;
            }
            m.save();
            frame.resume = resumeEntryValue;
            m.read(entryFor(frame.node).nodeValue);
        }

        void resumeEntryKey(ParseMachine &m, Frame &frame) {
            if (m.result->isError()) {
                finishEntry(m, frame, ASTNode::children(std::move(*m.result)));
                return;
            }
            m.save();
            frame.resume = resumeEntrySeparator;
            m.read(entryFor(frame.node).nodeSeparator);
        }

        void startEntry(ParseMachine &m, const Node::NodeWithType &node) {
            m.reader().push();
            m.begin(node, resumeEntryKey);
            m.read(entryFor(node).nodeKey);
        }

        void startNode(ParseMachine &m, const Node::NodeEntry &node) {
            startEntry(m, node);
        }

        void startNode(ParseMachine &m, const Node::NodeJsonEntry &node) {
            startEntry(m, node);
        }

        ASTNode makeOptionalResult(ParseMachine &m, const Node::NodeWithType &node) {
            const auto &value = *m.result;
            if (!value.isError() || std::ranges::any_of(value.errorReasons, [&](const auto &error) {
                    return error->start > value.tokens.startIndex;
                })) {
                return ASTNode::andNode(node, ASTNode::children(std::move(*m.result)), m.reader().collect());
            }
            m.reader().restore();
            TokensView tokens(m.reader().lexerResult, m.reader().index, m.reader().index);
            return ASTNode::orNode(node, ASTNode::children(ASTNode::simpleNode(node, tokens), std::move(*m.result)), tokens);
        }

        void resumeOptional(ParseMachine &m, Frame &frame) {
            m.finish(makeOptionalResult(m, frame.node));
        }

        void startNode(ParseMachine &m, const Node::NodeOptional &node) {
            m.reader().push();
            m.reader().skipSpace();
            if (m.read(node.optionalNode)) {
                m.complete(makeOptionalResult(m, node));
            } else {
                m.begin(node, resumeOptional);
            }
        }

        void resumeBlockState(ParseMachine &m, Frame &frame) {
            auto blockId = m.take();
            auto blockState = wrapChild(frame.node, std::move(*m.result), ASTNodeId::NODE_BLOCK_BLOCK_STATE);
            m.finish(ASTNode::andNode(frame.node, ASTNode::children(std::move(blockId), std::move(blockState)),
                                      m.reader().collect(), nullptr, ASTNodeId::NODE_BLOCK_BLOCK_AND_BLOCK_STATE));
        }

        void resumeBlockBracket(ParseMachine &m, Frame &frame) {
            const auto &node = asNode<Node::NodeBlock>(frame.node);
            m.reader().restore();
            if (m.result->isError()) {
                m.finish(ASTNode::andNode(node, ASTNode::children(m.take()), m.reader().collect(),
                                          nullptr, ASTNodeId::NODE_BLOCK_BLOCK_AND_BLOCK_STATE));
                return;
            }
            const auto text = m.saved.back().tokens.string();
            const auto hash = XXH3_64bits(text.data(), text.size() * sizeof(char16_t));
            for (const auto &item: *node.blockIds->blockStateValues) {
                if (item->fastMatch(hash) || item->getIdWithNamespace()->fastMatch(hash)) {
                    frame.resume = resumeBlockState;
                    m.read(std::static_pointer_cast<BlockId>(item)->getNode(node.blockIds->blockPropertyDescriptions));
                    return;
                }
            }
            frame.resume = resumeBlockState;
            m.read(BlockId::getNodeAllBlockState());
        }

        void resumeBlockId(ParseMachine &m, Frame &frame) {
            const auto &node = asNode<Node::NodeBlock>(frame.node);
            auto blockId = wrapChild(node, std::move(*m.result), ASTNodeId::NODE_BLOCK_BLOCK_ID);
            if (node.nodeBlockType == Node::NodeBlockType::BLOCK || blockId.isError()) {
                m.reader().pop();
                m.finish(std::move(blockId));
                return;
            }
            m.saved.push_back(std::move(blockId));
            m.reader().push();
            frame.resume = resumeBlockBracket;
            m.read(Node::NodeBlock::nodeBlockStateLeftBracket);
        }

        void startNode(ParseMachine &m, const Node::NodeBlock &node) {
            m.reader().push();
            m.begin(node, resumeBlockId);
            m.read(node.nodeBlockId);
        }

        void nextItemOption(ParseMachine &m, Frame &frame);

        Node::NodeWithType itemOption(const ParseMachine &m, const Frame &frame) {
            const auto &node = asNode<Node::NodeItem>(frame.node);
            const auto offset = frame.children.size();
            const bool clear = node.nodeItemType == Node::NodeItemType::ITEM_CLEAR;
            if (offset == 2) return node.nodeComponent;
            if (offset == static_cast<size_t>(clear)) return Node::NodeItem::nodeCount;
            return m.linkedNodes.back();
        }

        void finishItem(ParseMachine &m, Frame &frame) {
            m.linkedNodes.pop_back();
            auto id = m.take();
            auto options = ASTNode::andNode(frame.node, std::move(frame.children), m.reader().collect());
            m.finish(ASTNode::andNode(frame.node, ASTNode::children(std::move(id), std::move(options)), m.reader().collect()));
        }

        void resumeItemOption(ParseMachine &m, Frame &frame) {
#if CHelperDebug
            debugCheckTokenIndex(itemOption(m, frame), frame.tokenDepth, m.reader());
#endif
            const bool error = m.result->isError();
            const auto tokens = m.reader().collect();
            if (error && tokens.isEmpty()) {
                m.reader().restore();
                finishItem(m, frame);
                return;
            }
            frame.children.push_back(std::move(*m.result));
            m.reader().pop();
            if (error) {
                finishItem(m, frame);
            } else {
                nextItemOption(m, frame);
            }
        }

        void nextItemOption(ParseMachine &m, Frame &frame) {
            const auto &node = asNode<Node::NodeItem>(frame.node);
            const auto offset = frame.children.size();
            const bool clear = node.nodeItemType == Node::NodeItemType::ITEM_CLEAR;
            if (offset == (clear ? 2 : 3)) {
                finishItem(m, frame);
                return;
            }
            m.reader().push();
            m.reader().push();
            frame.tokenDepth = m.reader().indexStack.size();
            m.read(itemOption(m, frame));
        }

        void resumeItemId(ParseMachine &m, Frame &frame) {
            const auto &node = asNode<Node::NodeItem>(frame.node);
            const auto text = m.result->tokens.string();
            const auto hash = XXH3_64bits(text.data(), text.size() * sizeof(char16_t));
            Node::NodeWithType data = Node::NodeItem::nodeAllData;
            for (const auto &item: *node.itemIds) {
                if (item->fastMatch(hash) || item->getIdWithNamespace()->fastMatch(hash)) {
                    data = std::static_pointer_cast<ItemId>(item)->getNode();
                    break;
                }
            }
            m.linkedNodes.push_back(data);
            m.save();
            m.reader().push();
            frame.resume = resumeItemOption;
            nextItemOption(m, frame);
        }

        void startNode(ParseMachine &m, const Node::NodeItem &node) {
            m.reader().push();
            m.begin(node, resumeItemId);
            m.read(node.nodeItemId);
        }

        void resumeEqualValue(ParseMachine &m, Frame &frame) {
            auto separator = m.take();
            auto key = m.take();
            m.finish(ASTNode::andNode(frame.node, ASTNode::children(std::move(key), std::move(separator), std::move(*m.result)),
                                      m.reader().collect()));
        }

        void resumeEqualSeparator(ParseMachine &m, Frame &frame) {
            auto separator = wrapChild(frame.node, std::move(*m.result));
            const auto nodeValue = m.linkedNodes.back();
            m.linkedNodes.pop_back();
            if (separator.isError()) {
                m.finish(ASTNode::andNode(frame.node, ASTNode::children(m.take(), std::move(separator)), m.reader().collect()));
                return;
            }
            m.saved.push_back(std::move(separator));
            frame.resume = resumeEqualValue;
            m.read(nodeValue);
        }

        void resumeEqualKey(ParseMachine &m, Frame &frame) {
            const auto &node = asNode<Node::NodeEqualEntry>(frame.node);
            auto key = wrapChild(node, std::move(*m.result));
            if (key.isError()) {
                m.finish(ASTNode::andNode(node, ASTNode::children(std::move(key)), m.reader().collect()));
                return;
            }
            const auto text = key.tokens.string();
            const auto setting = std::ranges::find_if(node.equalDatas, [&](const auto &setting) {
                return setting.name == text;
            });
            const bool found = setting != node.equalDatas.end();
            m.linkedNodes.push_back(found ? setting->nodeValue : Node::NodeAny::getNodeAny());
            m.saved.push_back(std::move(key));
            frame.resume = resumeEqualSeparator;
            m.read(!found || setting->canUseNotEqual ? Node::NodeWithType(Node::NodeEqualEntry::nodeEqualOrNotEqual)
                                                     : Node::NodeWithType(Node::NodeEqualEntry::nodeEqual));
        }

        void startNode(ParseMachine &m, const Node::NodeEqualEntry &node) {
            m.reader().push();
            m.begin(node, resumeEqualKey);
            m.read(node.nodeKey);
        }

        void readCoordinatePrefix(ParseMachine &m) {
            m.reader().push();
            m.reader().push();
            m.read(Node::NodeRelativeFloat::nodePreSymbol);
        }

        void resumeRelativeFloat(ParseMachine &m, Frame &frame) {
            const auto &node = asNode<Node::NodeRelativeFloat>(frame.node);
            auto [type, value] = finishRelativeFloat(node, m.reader(), std::move(*m.result));
            if (!value.isError() && !node.canUseCaretNotation && type == NodeRelativeFloatType::LOCAL_COORDINATE) {
                auto tokens = value.tokens;
                m.finish(ASTNode::andNode(node, ASTNode::children(std::move(value)), std::move(tokens), nullptr, ASTNodeId::NODE_RELATIVE_FLOAT_WITH_ERROR));
            } else {
                m.finish(std::move(value));
            }
        }

        void startNode(ParseMachine &m, const Node::NodeRelativeFloat &node) {
            m.begin(node, resumeRelativeFloat);
            readCoordinatePrefix(m);
        }

        void resumePosition(ParseMachine &m, Frame &frame) {
            auto [type, coord] = finishRelativeFloat(frame.node, m.reader(), std::move(*m.result));
            if (frame.children.empty() && coord.isError() && !coord.tokens.isEmpty()) {
                m.reader().pop();
                auto tokens = coord.tokens;
                m.finish(ASTNode::andNode(frame.node, ASTNode::children(std::move(coord)), std::move(tokens), nullptr, ASTNodeId::NODE_POSITION_POSITIONS));
                return;
            }
            frame.mark += type == NodeRelativeFloatType::LOCAL_COORDINATE;
            frame.children.push_back(std::move(coord));
            if (frame.children.size() != 3) {
                readCoordinatePrefix(m);
                return;
            }

            auto result = ASTNode::andNode(frame.node, std::move(frame.children), m.reader().collect(), nullptr, ASTNodeId::NODE_POSITION_POSITIONS);
            if (!result.isError() && (frame.mark == 1 || frame.mark == 2)) {
                auto tokens = result.tokens;
                m.finish(ASTNode::andNode(frame.node, ASTNode::children(std::move(result)), std::move(tokens), nullptr, ASTNodeId::NODE_POSITION_POSITIONS_WITH_ERROR));
            } else {
                m.finish(std::move(result));
            }
        }

        void startNode(ParseMachine &m, const Node::NodePosition &node) {
            m.reader().push();
            m.begin(node, resumePosition).children.reserve(3);
            readCoordinatePrefix(m);
        }

        void resumeJsonString(ParseMachine &m, Frame &frame) {
            auto inner = m.leaveInput();
            debugCheckTokenIndex(inner->mainNode, 0, *inner->reader);
            const auto start = inner->tokens.startIndex;
            auto result = ASTNode::andNode(frame.node, ASTNode::children(std::move(*m.result)), std::move(inner->tokens),
                                           inner->error, ASTNodeId::NODE_STRING_INNER);
            if (inner->error == nullptr) {
                for (auto &error: result.errorReasons) {
                    error->start = inner->decoded.convert(error->start) + start;
                    error->end = inner->decoded.convert(error->end) + start;
                }
            }
            m.finish(std::move(result));
        }

        void readDecodedInput(ParseMachine &m, Frame &frame) {
            frame.resume = resumeJsonString;
            m.readInput();
        }

        void startNode(ParseMachine &m, const Node::NodeJsonString &node) {
            auto tokens = m.reader().readTokenView();
            const auto text = tokens.string();
            std::shared_ptr<ErrorReason> error;
            if (text.empty()) {
                error = ErrorReasons::emptyString(ErrorReasonLevel::INCOMPLETE, tokens);
            } else if (text[0] != '"' || text.size() == 1 || text.back() != '"') {
                error = ErrorReasons::quotedStringRequired(ErrorReasonLevel::CONTENT_ERROR, tokens, text);
            }
            if (text.empty() || text[0] != '"' || !node.data.has_value() || node.data->nodes.empty()) {
                m.complete(ASTNode::simpleNode(node, std::move(tokens), std::move(error)));
                return;
            }

            JsonUtil::DecodedStringView decoded(text);
            if (decoded.errorReason != nullptr) {
                decoded.errorReason->start += tokens.startIndex;
                decoded.errorReason->end += tokens.startIndex;
                auto child = ASTNode::simpleNode(node, tokens, decoded.errorReason);
                m.complete(ASTNode::andNode(node, ASTNode::children(std::move(child)), std::move(tokens),
                                            std::move(error), ASTNodeId::NODE_STRING_INNER));
                return;
            }
            m.begin(node, readDecodedInput);
            m.enterInput(node.nodeData, std::move(decoded), std::move(tokens), std::move(error));
        }

        struct NodeHandler {
            StartNode start;
            bool immediate;
        };

        template<class NodeType>
        constexpr NodeHandler makeNodeHandler() {
            using Immediate = void (*)(ParseOutput &, const NodeType &);
            using Deferred = void (*)(ParseMachine &, const NodeType &);
            using WithSpace = void (*)(ParseMachine &, const NodeType &, bool);
            constexpr bool immediate = requires { static_cast<Immediate>(startNode); };
            constexpr bool deferred = requires { static_cast<Deferred>(startNode); };
            constexpr bool withSpace = requires { static_cast<WithSpace>(startNode); };
            static_assert(immediate + deferred + withSpace == 1, "Each grammar node must have exactly one parser");
            return {+[](ParseMachine &machine, ParseRequest request) {
                        const auto &node = asNode<NodeType>(request.node);
                        if constexpr (immediate) {
                            startNode(static_cast<ParseOutput &>(machine), node);
                        } else if constexpr (withSpace) {
                            startNode(machine, node, request.requireSpace);
                        } else {
                            startNode(machine, node);
                        }
                    },
                    immediate};
        }

        constexpr auto nodeHandlers = [] {
            std::array<NodeHandler, Node::NodeTypeId::NodeTypeIdCount> handlers{};
            Node::forEachNodeType([&]<class NodeType>() {
                handlers[NodeType::nodeTypeId] = makeNodeHandler<NodeType>();
            });
            return handlers;
        }();

        const NodeHandler &handlerFor(const Node::NodeWithType &node) {
#if CHelperDebug
            if (node.nodeTypeId >= nodeHandlers.size()) [[unlikely]]
                throw std::runtime_error("invalid nodeTypeId");
            if (node.data == nullptr) [[unlikely]]
                throw std::runtime_error("node data is null");
#endif
            return nodeHandlers[node.nodeTypeId];
        }

        bool ParseMachine::read(const Node::NodeWithType &node, bool requireSpace) {
            const auto &handler = handlerFor(node);
            if (handler.immediate) {
                handler.start(*this, {node, requireSpace});
                return true;
            }
            result.reset();
            const auto bit = typeBit(node.nodeTypeId);
            if ((activeTypes & bit) != 0) {
                request = {node, requireSpace};
                // 调用退出的顺序是从内到外。先留出连续槽位，按倒序填入。
                // 正在恢复的最外层续帧已经占有槽位，不重复保存。
                const auto directCount = static_cast<size_t>(std::popcount(activeTypes)) - resuming;
                nextSuspendedSlot = frames.reservePending(directCount);
                pending = handler.start;
                return false;
            }
            startDirectly(handler.start, {node, requireSpace}, bit);
            return pending == nullptr;
        }

        void ParseMachine::continueFrame(std::optional<Frame> &frame) {
            while (frame && pending == nullptr) {
                frame->resume(*this, *frame);
            }
        }

        void ParseMachine::startDirectly(StartNode start, ParseRequest next, uint64_t bit) {
            std::optional<Frame> frame;
            auto *parent = std::exchange(currentFrame, &frame);
            activeTypes |= bit;
            start(*this, next);
            continueFrame(frame);
            if (pending != nullptr) frames.store(--nextSuspendedSlot, std::move(frame));
            activeTypes &= ~bit;
            currentFrame = parent;
        }

        void ParseMachine::resumeDirectly() {
            auto &frame = frames.back();
            if (frame) {
                currentFrame = &frame;
                activeTypes = typeBit(frame->node.nodeTypeId);
                resuming = true;
                continueFrame(frame);
                resuming = false;
                activeTypes = 0;
                currentFrame = nullptr;
            }
            if (pending == nullptr) frames.pop();
        }

        ASTNode ParseMachine::run(const Node::NodeWithType &root) {
            read(root);
            while (pending != nullptr || !frames.empty()) {
                if (const auto start = std::exchange(pending, nullptr)) {
                    startDirectly(start, request, typeBit(request.node.nodeTypeId));
                } else {
                    resumeDirectly();
                }
            }
            return std::move(*result);
        }

    }// namespace

    ASTNode parse(std::u16string_view content, Node::NodeWithType mainNode) {
        ErrorReasonMemoryScope errorMemory;
        InnerLexerScope lexerScope;
        TokenReader tokenReader(lexerScope.lex(content));
        const size_t index = tokenReader.indexStack.size();
        auto result = ParseMachine(tokenReader).run(mainNode);
        debugCheckTokenIndex(mainNode, index, tokenReader);
        return result;
    }

    ASTNode parse(const std::u16string_view content, const CPack &cpack) {
        return parse(content, cpack.mainNode);
    }

}// namespace CHelper::Parser
