import { ChangeSet, RangeSetBuilder, StateEffect, StateField } from '@codemirror/state'
import type { ChangeDesc } from '@codemirror/state'
import { Decoration, EditorView, ViewPlugin } from '@codemirror/view'
import type { DecorationSet, ViewUpdate } from '@codemirror/view'
import { darkSyntax } from 'virtual:chelper-compose-syntax'

export type SyntaxTokens = readonly number[] | Uint8Array

const lightSyntax: Record<number, string> = {
  1: '#4fad63', // boolean
  2: '#4fad63', // float
  3: '#4fad63', // integer
  4: '#4fad63', // symbol
  5: '#d4ac0d', // id
  6: '#07c160', // target selector
  7: '#9f20a7', // command
  8: '#836c0a', // bracket1
  9: '#9f20a7', // bracket2
  10: '#4571e1', // bracket3
  11: '#d95a53', // string
  12: '#0fa0c8', // null
  13: '#0fa0c8', // range
  14: '#0fa0c8', // literal
}

export function syntaxColors(dark: boolean): Record<string, string> {
  const colors: Record<string, string> = {
    '--command-text': dark ? 'var(--foreground)' : '#000000',
  }
  for (const [token, color] of Object.entries(dark ? darkSyntax : lightSyntax)) {
    colors[`--command-token-${token}`] = color
  }
  return colors
}

const tokenMarks = new Map(
  Object.keys(lightSyntax).map((token) => [
    Number(token),
    Decoration.mark({
      class: 'command-token',
      attributes: { style: `color: var(--command-token-${token})` },
    }),
  ]),
)

export const setEditorSyntax = StateEffect.define<SyntaxTokens>()
interface SyntaxSnapshot {
  tokens: SyntaxTokens
  changes: ChangeDesc
}

const syntax = StateField.define<SyntaxSnapshot | undefined>({
  create: () => undefined,
  update(snapshot, transaction) {
    for (const effect of transaction.effects) {
      if (effect.is(setEditorSyntax)) {
        return { tokens: effect.value, changes: ChangeSet.empty(transaction.newDoc.length) }
      }
    }
    if (snapshot && transaction.docChanged) {
      return { tokens: snapshot.tokens, changes: snapshot.changes.composeDesc(transaction.changes) }
    }
    return snapshot
  },
})

function visibleMarks(view: EditorView): DecorationSet {
  const snapshot = view.state.field(syntax)
  if (!snapshot?.tokens.length) return Decoration.none

  const marks = new RangeSetBuilder<Decoration>()
  // 保留未修改区间的高亮，预编辑文本交给系统输入法。仅处理编辑器实际渲染的区间。
  snapshot.changes.iterGaps((oldStart, newStart, length) => {
    for (const { from, to } of view.visibleRanges) {
      const offset = oldStart - newStart
      let position = Math.max(from, newStart)
      const end = Math.min(to, newStart + length, snapshot.tokens.length - offset)
      while (position < end) {
        const token = snapshot.tokens[position + offset]
        let next = position + 1
        while (next < end && snapshot.tokens[next + offset] === token) next++
        const mark = tokenMarks.get(token)
        if (mark) marks.add(position, next, mark)
        position = next
      }
    }
  })
  return marks.finish()
}

export const editorSyntax = [
  syntax,
  ViewPlugin.fromClass(
    class {
      decorations: DecorationSet

      constructor(view: EditorView) {
        this.decorations = visibleMarks(view)
      }

      update(update: ViewUpdate): void {
        if (
          update.viewportChanged ||
          update.docChanged ||
          update.startState.field(syntax) !== update.state.field(syntax)
        ) {
          this.decorations = visibleMarks(update.view)
        }
      }
    },
    { decorations: (plugin) => plugin.decorations },
  ),
]
