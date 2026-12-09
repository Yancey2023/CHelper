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
#include <concepts>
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
    }// namespace

    using LeafParser = ASTNode (*)(const Node::NodeWithType &, TokenReader &);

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
    struct Parser<Node::NodeCommandName> {
        static ASTNode getASTNode(const Node::NodeCommandName &node, TokenReader &tokenReader) {
            return tokenReader.readStringASTNode(node);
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

    namespace {

        template<class NodeType>
        const NodeType &asNode(const Node::NodeWithType &node) {
            return *static_cast<const NodeType *>(node.data);
        }

        constexpr auto leafParsers = [] {
            std::array<LeafParser, Node::NodeTypeId::NodeTypeIdCount> result{};
            Node::forEachNodeType([&]<class NodeType>() {
                if constexpr (requires(const NodeType &node, TokenReader &reader) {
                                  { Parser<NodeType>::getASTNode(node, reader) } -> std::same_as<ASTNode>;
                              }) {
                    result[NodeType::nodeTypeId] = +[](const Node::NodeWithType &node, TokenReader &reader) {
                        return Parser<NodeType>::getASTNode(asNode<NodeType>(node), reader);
                    };
                }
            });
            return result;
        }();

        struct ParseRequest {
            Node::NodeWithType node;
            bool requireSpace = false;
        };

        // Each frame stores only the continuation and partial syntax tree.
        // Frames, saved children, and branch cursors are shared by the whole
        // run. A child request never calls its parser on the current C++ stack.
        struct ParseMachine {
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

            TokenReader *currentInput;
            const Node::NodeCommand *lastCommandOwner = nullptr;
            const Node::NodePerCommand *lastCommand = nullptr;
            std::u16string_view lastCommandName;
            std::vector<Frame> frames;
            std::vector<ASTNode> saved;
            std::vector<size_t> branchEnds;
            std::vector<Node::NodeWithType> linkedNodes;
            std::vector<std::unique_ptr<InnerInput>> innerInputs;
            std::optional<ParseRequest> request;
            std::optional<ASTNode> result;

            explicit ParseMachine(TokenReader &reader) : currentInput(&reader) {}

            ~ParseMachine() {
                // 词法和诊断作用域通过线程局部指针串接，异常时也必须从内向外退出。
                while (!innerInputs.empty()) innerInputs.pop_back();
            }

            TokenReader &reader() const noexcept { return *currentInput; }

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
                return frames.emplace_back(node, resume);
            }

            void read(const Node::NodeWithType &node, bool requireSpace = false) {
                const auto type = node.nodeTypeId;
#if CHelperDebug
                if (type >= leafParsers.size()) [[unlikely]]
                    throw std::runtime_error("invalid nodeTypeId");
                if (node.data == nullptr) [[unlikely]]
                    throw std::runtime_error("node data is null");
#endif
                // 叶节点不挂起，直接把结果交给当前续帧。只有复合节点进入循环。
                if (const auto leaf = leafParsers[type]) {
                    result.emplace(leaf(node, reader()));
                } else {
                    result.reset();
                    request.emplace(node, requireSpace);
                }
            }

            void save() { saved.push_back(std::move(*result)); }

            ASTNode take() {
                auto node = std::move(saved.back());
                saved.pop_back();
                return node;
            }

            void finish(ASTNode &&node) {
                frames.pop_back();
                result.emplace(std::move(node));
            }

            void finishAnd(Frame &frame) {
                finish(ASTNode::andNode(frame.node, std::move(frame.children), reader().collect()));
            }
        };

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

        ASTNode parseWrappedLeaf(const Node::NodeWrapped &node, TokenReader &reader, LeafParser leaf) {
            const auto expectedDepth = reader.indexStack.size();
            auto result = leaf(node.innerNode, reader);
            debugCheckTokenIndex(node.innerNode, expectedDepth, reader);
            return result;
        }

        void startWrapped(ParseMachine &m, ParseRequest request) {
            const auto &node = asNode<Node::NodeWrapped>(request.node);
            const bool requireSpaceAfter = node.getNodeSerializable().getIsMustAfterSpace();
            if (!consumeWrappedSpace(node, m.reader(), request.requireSpace || requireSpaceAfter)) {
                m.result.emplace(missingWrappedSpace(node, m.reader()));
                return;
            }
            m.reader().push();
            if (const auto leaf = leafParsers[node.innerNode.nodeTypeId]) {
                auto child = parseWrappedLeaf(node, m.reader(), leaf);
                if (child.isError() || node.nextNodes.empty()) {
                    m.result.emplace(ASTNode::andNode(node, ASTNode::children(std::move(child)), m.reader().collect()));
                    return;
                }
                m.saved.push_back(std::move(child));
                auto &frame = m.begin(node, resumeWrappedBranch);
                frame.requireSpace = requireSpaceAfter;
                frame.children.reserve(node.nextNodes.size());
                nextWrappedBranch(m, frame);
                return;
            }
            auto &frame = m.begin(node, resumeWrappedValue);
            frame.requireSpace = requireSpaceAfter;
            frame.tokenDepth = m.reader().indexStack.size();
            m.read(node.innerNode);
        }

        void resumeCommand(ParseMachine &m, Frame &frame) {
            auto name = m.take();
            m.finish(ASTNode::andNode(frame.node, ASTNode::children(std::move(name), std::move(*m.result)),
                                      m.reader().collect(), nullptr, ASTNodeId::NODE_COMMAND_COMMAND));
        }

        void startCommand(ParseMachine &m, ParseRequest request) {
            const auto &node = asNode<Node::NodeCommand>(request.node);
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
                m.result.emplace(ASTNode::andNode(node, ASTNode::children(std::move(name)), std::move(tokens),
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
            m.result.emplace(ASTNode::andNode(node, ASTNode::children(std::move(name)), std::move(tokens),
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

        void startCommandVariants(ParseMachine &m, ParseRequest request) {
            const auto &node = asNode<Node::NodePerCommand>(request.node);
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

        void startRepeat(ParseMachine &m, ParseRequest request) {
            const auto &node = asNode<Node::NodeRepeat>(request.node);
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

        std::optional<ASTNode> readFirstLeaf(const Node::NodeWithType &first, TokenReader &reader) {
            if (first.nodeTypeId == Node::NodeTypeId::WRAPPED) {
                const auto &wrapped = asNode<Node::NodeWrapped>(first);
                if (wrapped.nextNodes.empty()) {
                    if (const auto leaf = leafParsers[wrapped.innerNode.nodeTypeId]) {
                        if (!consumeWrappedSpace(wrapped, reader, wrapped.getNodeSerializable().getIsMustAfterSpace())) {
                            return missingWrappedSpace(wrapped, reader);
                        }
                        reader.push();
                        auto child = parseWrappedLeaf(wrapped, reader, leaf);
                        return ASTNode::andNode(wrapped, ASTNode::children(std::move(child)), reader.collect());
                    }
                }
            } else if (auto leaf = leafParsers[first.nodeTypeId]) {
                return leaf(first, reader);
            }
            return std::nullopt;
        }

        void startAnd(ParseMachine &m, ParseRequest request) {
            const auto &node = asNode<Node::NodeAnd>(request.node);
            m.reader().push();
            if (node.childNodes.empty()) {
                m.result.emplace(ASTNode::andNode(node, ASTNode::children(), m.reader().collect()));
                return;
            }
            const auto &first = node.childNodes.front();
            if (auto result = readFirstLeaf(first, m.reader())) {
                // 首个叶节点失败时保留原诊断和子树，并直接结束该候选。
                if (result->isError()) {
                    m.result.emplace(ASTNode::andNode(node, ASTNode::children(std::move(*result)), m.reader().collect()));
                    return;
                }
                m.result.emplace(std::move(*result));
                auto &frame = m.begin(node, resumeAnd);
                resumeAnd(m, frame);
            } else {
                m.begin(node, resumeAnd);
                m.read(first);
            }
        }

        void resumeOr(ParseMachine &m, Frame &frame) {
            const auto &node = asNode<Node::NodeOr>(frame.node);
            const bool accepted = node.isUseFirst && !m.result->isError();
            frame.children.push_back(std::move(*m.result));
            if (!node.isAttachToEnd) m.branchEnds.push_back(m.reader().index);
            m.reader().restore();
            if (!accepted && frame.children.size() < node.childNodes.size()) {
                m.reader().push();
                m.read(node.childNodes[frame.children.size()]);
                return;
            }
            if (node.isAttachToEnd) {
                m.reader().push();
                m.reader().skipToLF();
                const auto tokens = m.reader().collect();
                m.finish(ASTNode::orNode(node, std::move(frame.children), tokens, node.defaultErrorReason, node.nodeId));
            } else {
                auto result = ASTNode::orNode(node, std::move(frame.children), nullptr, node.defaultErrorReason, node.nodeId);
                m.reader().index = m.branchEnds[frame.mark + result.whichBest];
                m.branchEnds.resize(frame.mark);
                m.finish(std::move(result));
            }
        }

        void resumeSingleOr(ParseMachine &m, Frame &frame) {
            const auto &node = asNode<Node::NodeOr>(frame.node);
            auto child = ASTNode::children(std::move(*m.result));
            if (node.isAttachToEnd) {
                m.reader().restore();
                m.reader().push();
                m.reader().skipToLF();
                const auto tokens = m.reader().collect();
                m.finish(ASTNode::orNode(node, std::move(child), tokens, node.defaultErrorReason, node.nodeId));
            } else {
                // 唯一分支的结束位置就是最终游标。
                m.reader().pop();
                m.finish(ASTNode::orNode(node, std::move(child), nullptr, node.defaultErrorReason, node.nodeId));
            }
        }

        void startOr(ParseMachine &m, ParseRequest request) {
            const auto &node = asNode<Node::NodeOr>(request.node);
#if CHelperDebug
            if (node.childNodes.empty()) [[unlikely]]
                throw std::runtime_error("OR node must have at least one child node");
#endif
            if (node.childNodes.size() == 1) {
                m.begin(node, resumeSingleOr);
            } else {
                auto &frame = m.begin(node, resumeOr);
                frame.mark = m.branchEnds.size();
                if (!node.isUseFirst) frame.children.reserve(node.childNodes.size());
            }
            m.reader().push();
            m.read(node.childNodes.front());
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

        void startList(ParseMachine &m, ParseRequest request) {
            m.reader().push();
            m.begin(request.node, resumeListLeft);
            m.read(asNode<Node::NodeList>(request.node).nodeLeft);
        }

        void resumeWrapper(ParseMachine &m, Frame &frame) {
            m.finish(wrapChild(frame.node, std::move(*m.result)));
        }

        void startWrapper(ParseMachine &m, const Node::NodeWithType &wrapper, const Node::NodeWithType &child) {
            m.begin(wrapper, resumeWrapper);
            m.read(child);
        }

        void startJsonElement(ParseMachine &m, ParseRequest request) {
            startWrapper(m, request.node, asNode<Node::NodeJsonElement>(request.node).start);
        }

        void startJsonObject(ParseMachine &m, ParseRequest request) {
            startWrapper(m, request.node, asNode<Node::NodeJsonObject>(request.node).nodeList);
        }

        void startJson(ParseMachine &m, ParseRequest request) {
            startWrapper(m, request.node, asNode<Node::NodeJson>(request.node).nodeJson);
        }

        void startIntegerWithUnit(ParseMachine &m, ParseRequest request) {
            startWrapper(m, request.node, asNode<Node::NodeIntegerWithUnit>(request.node).nodeIntegerMaybeHaveUnit);
        }

        void startAny(ParseMachine &m, ParseRequest request) {
            startWrapper(m, request.node, asNode<Node::NodeAny>(request.node).nodeAny);
        }

        void startSelector(ParseMachine &m, ParseRequest request) {
            const auto &node = asNode<Node::NodeTargetSelector>(request.node);
            if (auto wildcard = Parser<Node::NodeWildcardArgument>::tryParseWildcard(node, m.reader())) {
                m.result.emplace(std::move(*wildcard));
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

        void startJsonList(ParseMachine &m, ParseRequest request) {
            const auto &node = asNode<Node::NodeJsonList>(request.node);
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

        void startEntry(ParseMachine &m, ParseRequest request) {
            m.reader().push();
            m.begin(request.node, resumeEntryKey);
            m.read(entryFor(request.node).nodeKey);
        }

        void resumeOptional(ParseMachine &m, Frame &frame) {
            const auto &value = *m.result;
            if (!value.isError() || std::ranges::any_of(value.errorReasons, [&](const auto &error) {
                    return error->start > value.tokens.startIndex;
                })) {
                m.finish(ASTNode::andNode(frame.node, ASTNode::children(std::move(*m.result)), m.reader().collect()));
                return;
            }
            m.reader().restore();
            TokensView tokens(m.reader().lexerResult, m.reader().index, m.reader().index);
            m.finish(ASTNode::orNode(frame.node, ASTNode::children(ASTNode::simpleNode(frame.node, tokens), std::move(*m.result)), tokens));
        }

        void startOptional(ParseMachine &m, ParseRequest request) {
            m.reader().push();
            m.reader().skipSpace();
            m.begin(request.node, resumeOptional);
            m.read(asNode<Node::NodeOptional>(request.node).optionalNode);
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

        void startBlock(ParseMachine &m, ParseRequest request) {
            m.reader().push();
            m.begin(request.node, resumeBlockId);
            m.read(asNode<Node::NodeBlock>(request.node).nodeBlockId);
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

        void startItem(ParseMachine &m, ParseRequest request) {
            m.reader().push();
            m.begin(request.node, resumeItemId);
            m.read(asNode<Node::NodeItem>(request.node).nodeItemId);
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

        void startEqualEntry(ParseMachine &m, ParseRequest request) {
            m.reader().push();
            m.begin(request.node, resumeEqualKey);
            m.read(asNode<Node::NodeEqualEntry>(request.node).nodeKey);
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

        void startRelativeFloat(ParseMachine &m, ParseRequest request) {
            m.begin(request.node, resumeRelativeFloat);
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

        void startPosition(ParseMachine &m, ParseRequest request) {
            m.reader().push();
            m.begin(request.node, resumePosition).children.reserve(3);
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

        void startJsonString(ParseMachine &m, ParseRequest request) {
            const auto &node = asNode<Node::NodeJsonString>(request.node);
            auto tokens = m.reader().readTokenView();
            const auto text = tokens.string();
            std::shared_ptr<ErrorReason> error;
            if (text.empty()) {
                error = ErrorReasons::emptyString(ErrorReasonLevel::INCOMPLETE, tokens);
            } else if (text[0] != '"' || text.size() == 1 || text.back() != '"') {
                error = ErrorReasons::quotedStringRequired(ErrorReasonLevel::CONTENT_ERROR, tokens, text);
            }
            if (text.empty() || text[0] != '"' || !node.data.has_value() || node.data->nodes.empty()) {
                m.result.emplace(ASTNode::simpleNode(node, std::move(tokens), std::move(error)));
                return;
            }

            JsonUtil::DecodedStringView decoded(text);
            if (decoded.errorReason != nullptr) {
                decoded.errorReason->start += tokens.startIndex;
                decoded.errorReason->end += tokens.startIndex;
                auto child = ASTNode::simpleNode(node, tokens, decoded.errorReason);
                m.result.emplace(ASTNode::andNode(node, ASTNode::children(std::move(child)), std::move(tokens),
                                                  std::move(error), ASTNodeId::NODE_STRING_INNER));
                return;
            }
            m.begin(request.node, readDecodedInput);
            m.enterInput(node.nodeData, std::move(decoded), std::move(tokens), std::move(error));
        }


        using Start = void (*)(ParseMachine &, ParseRequest);

        constexpr auto compositeParsers = [] {
            using namespace Node::NodeTypeId;
            std::array<Start, NodeTypeIdCount> result{};
            result[WRAPPED] = startWrapped;
            result[COMMAND] = startCommand;
            result[PER_COMMAND] = startCommandVariants;
            result[REPEAT] = startRepeat;
            result[AND] = startAnd;
            result[OR] = startOr;
            result[LIST] = startList;
            result[JSON_ELEMENT] = startJsonElement;
            result[JSON_OBJECT] = startJsonObject;
            result[JSON] = startJson;
            result[INTEGER_WITH_UNIT] = startIntegerWithUnit;
            result[ANY] = startAny;
            result[TARGET_SELECTOR] = startSelector;
            result[JSON_LIST] = startJsonList;
            result[ENTRY] = startEntry;
            result[JSON_ENTRY] = startEntry;
            result[OPTIONAL] = startOptional;
            result[BLOCK] = startBlock;
            result[ITEM] = startItem;
            result[EQUAL_ENTRY] = startEqualEntry;
            result[RELATIVE_FLOAT] = startRelativeFloat;
            result[POSITION] = startPosition;
            result[JSON_STRING] = startJsonString;
            return result;
        }();

        static_assert([] {
            for (size_t i = 0; i < leafParsers.size(); ++i) {
                if ((leafParsers[i] == nullptr) == (compositeParsers[i] == nullptr)) return false;
            }
            return true;
        }(),
                      "Each grammar node must have exactly one parser");

        ASTNode parseNodes(const Node::NodeWithType &root, TokenReader &reader) {
            ParseMachine machine(reader);
            machine.read(root);
            while (machine.request.has_value() || !machine.frames.empty()) {
                if (machine.request.has_value()) {
                    const auto request = *machine.request;
                    machine.request.reset();
                    compositeParsers[request.node.nodeTypeId](machine, request);
                } else {
                    auto &frame = machine.frames.back();
                    frame.resume(machine, frame);
                }
            }
            return std::move(*machine.result);
        }

    }// namespace

    ASTNode parse(std::u16string_view content, Node::NodeWithType mainNode) {
        ErrorReasonMemoryScope errorMemory;
        InnerLexerScope lexerScope;
        TokenReader tokenReader(lexerScope.lex(content));
        const size_t index = tokenReader.indexStack.size();
        auto result = parseNodes(mainNode, tokenReader);
        debugCheckTokenIndex(mainNode, index, tokenReader);
        return result;
    }

    ASTNode parse(const std::u16string_view content, const CPack &cpack) {
        return parse(content, cpack.mainNode);
    }

}// namespace CHelper::Parser
