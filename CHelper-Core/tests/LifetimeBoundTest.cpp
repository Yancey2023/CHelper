/**
 * It is part of CHelper. CHelper is a command helper for Minecraft Bedrock Edition.
 * Copyright (C) 2026  Yancey
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#include <chelper/CHelperCore.h>
#include <chelper/CommandContext.h>
#include <chelper/command_structure/StructureBuilder.h>
#include <chelper/lexer/TokenReader.h>
#include <chelper/node/CommandNode.h>
#include <chelper/parser/ErrorReasonList.h>
#include <chelper/parser/Parser.h>
#include <chelper/syntax_highlight/SyntaxHighlight.h>
#include <chelper/util/JsonUtil.h>
#include <chelper/util/KMPMatcher.h>
#include <chelper/util/LifetimeBound.h>
#include <string>
#include <string_view>

namespace CHelper::LifetimeBoundTest {

    CHelperCore makeCore();
    CommandContext makeContext();
    CPack makePack();
    ASTNode makeAst();
    TokenReader makeTokenReader();
    TokensView makeTokensView();
#ifndef __apple_build_version__
    // AppleClang 17 misses lifetime diagnostics through these implicit view conversions.
    const Node::NodeInteger &borrowInteger(const Node::NodeInteger &node CHELPER_LIFETIME_BOUND);
#endif

    void borrowsFromTemporaryOwners() {
        // expected-warning@+1 {{temporary}}
        [[maybe_unused]] const auto &pack = makeCore().getCPack();
        // expected-warning@+1 {{full-expression}}
        [[maybe_unused]] const auto command = makeContext().getCommand();
        // expected-warning@+1 {{temporary}}
        [[maybe_unused]] const auto *ast = makeContext().getAstNode();
        // expected-warning@+1 {{temporary}}
        [[maybe_unused]] const auto suggestions = makeContext().getSuggestions(0);
        // expected-warning@+1 {{temporary}}
        [[maybe_unused]] const auto syntax = makeContext().getSyntaxResult();
        // expected-warning@+1 {{temporary}}
        [[maybe_unused]] const auto *grammar = makePack().getGrammar("main");
        // expected-warning@+1 {{temporary}}
        [[maybe_unused]] const auto parsed = Parser::parse(u"say hi", makePack());
        // expected-warning@+1 {{temporary}}
        [[maybe_unused]] const auto &child = makeAst().getBestNode();
        // expected-warning@+1 {{temporary}}
        [[maybe_unused]] const auto *error = ErrorReasonList{}.begin();
        // expected-warning@+1 {{temporary}}
        [[maybe_unused]] const auto *token = makeTokenReader().read();
        // expected-warning@+1 {{full-expression}}
        [[maybe_unused]] const auto text = makeTokensView().string();
        // expected-warning@+1 {{temporary}}
        [[maybe_unused]] const auto highlights = SyntaxHighlight::getSyntaxResult(makeAst());
        // expected-warning@+1 {{temporary}}
        [[maybe_unused]] const auto view = SyntaxHighlight::SyntaxResult(u"say hi").view();
#ifndef __apple_build_version__
        // expected-warning@+1 {{full-expression}}
        [[maybe_unused]] const auto grammarAst = Parser::parse(u"42", borrowInteger(Node::NodeInteger{}));
#endif
        std::u16string structure;
        // expected-warning@+1 {{full-expression}}
        [[maybe_unused]] const auto *builder = &CommandStructure::StructureBuilder(structure).appendSymbol(u'[');
    }

    void borrowsFromTemporaryText() {
#ifndef __apple_build_version__
        // expected-warning@+1 {{full-expression}}
        [[maybe_unused]] const Token token(TokenType::STRING, 0, std::u16string(u"hi"));
        // expected-warning@+1 {{full-expression}}
        [[maybe_unused]] const KMPMatcher matcher(std::u16string(u"hi"));
        // expected-warning@+1 {{full-expression}}
        [[maybe_unused]] const SyntaxHighlight::SyntaxResult syntax(std::u16string(u"say hi"));
        // expected-warning@+1 {{full-expression}}
        [[maybe_unused]] const JsonUtil::DecodedStringView decoded(std::u16string(u"\"hi\""));
#endif
        // expected-warning@+1 {{full-expression}}
        [[maybe_unused]] const auto escaped = JsonUtil::DecodedStringView(u"\"h\\u0069\"").string();
    }

    void validOwnership() {
        const auto context = makeContext();
        [[maybe_unused]] const auto command = context.getCommand();
        [[maybe_unused]] const auto suggestions = context.getSuggestions(0);
        auto syntax = context.getSyntaxResult();
        [[maybe_unused]] const auto syntaxView = syntax.view();
        [[maybe_unused]] const auto structure = makeContext().getStructure();
        [[maybe_unused]] const auto errors = makeContext().getErrorReasons();
        [[maybe_unused]] const auto tokenTypes = makeContext().getSyntaxResult().tokenTypes;
        [[maybe_unused]] const auto tokens = makeTokenReader().readTokenView();
        Node::NodeInteger integer;
        [[maybe_unused]] const auto parsedInteger = Parser::parse(std::u16string(u"42"), Node::NodeWithType(integer));
        [[maybe_unused]] const auto parsedAny = Parser::parse(u"42", Node::NodeAny::getNodeAny());
        [[maybe_unused]] const auto readInteger = makeTokenReader().readIntegerASTNode(Node::NodeWithType(integer));

        const auto text = std::u16string(u"\"hello\"");
        [[maybe_unused]] const Token token(TokenType::STRING, 0, u"hi");
        const KMPMatcher matcher(std::u16string_view(text).substr(1, 5));
        (void) matcher.match(std::u16string(u"hello"));
        const JsonUtil::DecodedStringView decoded(std::u16string_view(text).substr(0));
        [[maybe_unused]] const auto decodedText = decoded.string();
        [[maybe_unused]] const SyntaxHighlight::SyntaxResult literalSyntax(u"say hi");
    }

}// namespace CHelper::LifetimeBoundTest
