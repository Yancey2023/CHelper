<script setup lang="ts">
import { defaultKeymap, history, historyKeymap } from '@codemirror/commands'
import { Annotation, EditorSelection, EditorState } from '@codemirror/state'
import type { Text } from '@codemirror/state'
import { drawSelection, EditorView, keymap } from '@codemirror/view'
import { computed, nextTick, onBeforeUnmount, onMounted, ref, watch } from 'vue'
import { editorSyntax, setEditorSyntax, syntaxColors } from './EditorHighlight'
import type { SyntaxTokens } from './EditorHighlight'
import type { EditorCompletion, EditorValue } from '../types'

const props = defineProps<{
  modelValue: EditorValue
  syntaxTokens: SyntaxTokens
  dark?: boolean
}>()

const emit = defineEmits<{
  (e: 'update:modelValue', value: EditorValue): void
}>()

const host = ref<HTMLDivElement>()
const colors = computed(() => syntaxColors(props.dark ?? false))
const fromModel = Annotation.define<boolean>()
let editor: EditorView | undefined
let editContext: EventTarget | undefined
let lastPublished = props.modelValue
let appliedTokens: SyntaxTokens | undefined
let lastReadDoc: Text | undefined
let lastReadText = props.modelValue.text

function selectionOf(value: EditorValue) {
  const clamp = (offset: number) => Math.min(value.text.length, Math.max(0, offset))
  return EditorSelection.single(clamp(value.selectionStart), clamp(value.selectionEnd))
}

function readText(view: EditorView): string {
  if (lastReadDoc !== view.state.doc) {
    lastReadDoc = view.state.doc
    lastReadText = lastReadDoc.toString()
  }
  return lastReadText
}

function publish(view: EditorView): void {
  const text = readText(view)
  const { from: selectionStart, to: selectionEnd } = view.state.selection.main
  if (
    text !== lastPublished.text ||
    selectionStart !== lastPublished.selectionStart ||
    selectionEnd !== lastPublished.selectionEnd
  ) {
    lastPublished = { text, selectionStart, selectionEnd }
    emit('update:modelValue', lastPublished)
  }
}

function syncModel(): void {
  const view = editor
  if (!view || view.compositionStarted) return

  const value = props.modelValue
  const textChanged = value.text !== readText(view)
  const selection = selectionOf(value)
  const selectionChanged = !view.hasFocus && !view.state.selection.eq(selection)
  const tokensChanged = appliedTokens !== props.syntaxTokens
  if (!textChanged && !selectionChanged && !tokensChanged) return

  appliedTokens = props.syntaxTokens
  lastPublished = value
  view.dispatch({
    changes: textChanged ? { from: 0, to: view.state.doc.length, insert: value.text } : undefined,
    selection: textChanged || selectionChanged ? selection : undefined,
    effects: tokensChanged ? setEditorSyntax.of(props.syntaxTokens) : undefined,
    annotations: fromModel.of(true),
    scrollIntoView: textChanged && view.hasFocus,
  })
}

function finishComposition(): void {
  const view = editor
  queueMicrotask(() => {
    if (view && view === editor && !view.compositionStarted) {
      publish(view)
      if (appliedTokens !== props.syntaxTokens) void nextTick(syncModel)
    }
  })
}

onMounted(() => {
  if (!host.value) return
  editor = new EditorView({
    parent: host.value,
    state: EditorState.create({
      doc: props.modelValue.text,
      selection: selectionOf(props.modelValue),
      extensions: [
        drawSelection(),
        history(),
        keymap.of([{ key: 'Enter', run: () => true }, ...defaultKeymap, ...historyKeymap]),
        EditorView.clipboardInputFilter.of((text) => text.replace(/\r\n?|\n/g, ' ')),
        EditorState.transactionFilter.of((transaction) =>
          transaction.docChanged && transaction.newDoc.lines > 1 ? [] : transaction,
        ),
        EditorView.contentAttributes.of({
          class: 'editor',
          'aria-label': '命令输入',
          'aria-multiline': 'false',
          spellcheck: 'false',
          autocapitalize: 'off',
        }),
        EditorView.domEventObservers({ compositionend: finishComposition }),
        EditorView.updateListener.of((update) => {
          if (
            (update.docChanged || update.selectionSet) &&
            !update.view.compositionStarted &&
            !update.transactions.some((transaction) => transaction.annotation(fromModel))
          ) {
            publish(update.view)
          }
        }),
        editorSyntax,
      ],
    }),
  })
  if ('editContext' in editor.contentDOM && editor.contentDOM.editContext instanceof EventTarget) {
    editContext = editor.contentDOM.editContext
    editContext.addEventListener('compositionend', finishComposition)
  }
  syncModel()
})

onBeforeUnmount(() => {
  editContext?.removeEventListener('compositionend', finishComposition)
  editor?.destroy()
  editor = undefined
})

watch([() => props.modelValue, () => props.syntaxTokens], syncModel)
defineExpose({
  focus: () => editor?.focus(),
  applyCompletion({ from, to, insert, cursorPosition }: EditorCompletion): void {
    if (!editor || editor.compositionStarted) return
    editor.dispatch({
      changes: { from, to, insert },
      selection: { anchor: cursorPosition },
      scrollIntoView: true,
      userEvent: 'input.complete',
    })
  },
})
</script>

<template>
  <div ref="host" class="editor-shell" :style="colors"></div>
</template>

<style scoped>
.editor-shell {
  position: relative;
  color: var(--command-text);
  background-color: var(--background);
  border-radius: var(--radius);
  outline: 1px solid var(--input);
  outline-offset: -1px;
  overflow: hidden;
  font-family: ui-monospace, Consolas, monospace;
  font-size: 0.875rem;
  line-height: 1.25rem;
}

.editor-shell:focus-within {
  outline: 2px solid var(--ring);
  outline-offset: -2px;
}

.editor-shell :deep(.cm-editor.cm-focused) {
  outline: none;
}

.editor-shell :deep(.cm-scroller) {
  font-family: inherit;
  line-height: inherit;
  overflow-x: auto;
}

.editor-shell :deep(.cm-content) {
  font-family: inherit;
  min-height: 38px;
  padding: 0.5rem 0;
  caret-color: var(--foreground);
}

.editor-shell :deep(.cm-line) {
  padding: 0 var(--card-padding, 0.75rem);
}

.editor-shell :deep(.cm-editor > .cm-scroller > .cm-selectionLayer .cm-selectionBackground) {
  background-color: color-mix(in srgb, var(--ring) 33%, var(--background));
}

.editor-shell :deep(.cm-cursor) {
  border-left-color: var(--foreground);
}

@media (forced-colors: active) {
  .editor-shell :deep(.cm-editor > .cm-scroller > .cm-selectionLayer .cm-selectionBackground) {
    background-color: Highlight;
  }
}
</style>
