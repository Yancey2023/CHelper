import { EditorView } from '@codemirror/view'
import { mount } from '@vue/test-utils'
import { describe, expect, it } from 'vitest'
import Editor from './Editor.vue'
import type { EditorValue } from '../types'

const initialValue: EditorValue = { text: 'give @s', selectionStart: 0, selectionEnd: 4 }
const tokens = new Uint8Array([7, 7, 7, 7, 0, 6, 14])

function mountEditor() {
  const wrapper = mount(Editor, {
    props: { modelValue: initialValue, syntaxTokens: tokens },
    attachTo: document.body,
  })
  const view = EditorView.findFromDOM(wrapper.get('.editor').element as HTMLElement)!
  return { wrapper, view }
}

describe('Editor', () => {
  it('applies external text and selection without emitting the change back', async () => {
    const { wrapper, view } = mountEditor()
    try {
      await wrapper.setProps({
        modelValue: { text: 'say abc', selectionStart: 4, selectionEnd: 7 },
        syntaxTokens: new Uint8Array([7, 7, 7, 0, 11, 11, 11]),
      })
      expect(view.state.doc.toString()).toBe('say abc')
      expect(view.state.selection.main).toMatchObject({ from: 4, to: 7 })
      expect(wrapper.emitted('update:modelValue')).toBeUndefined()
    } finally {
      wrapper.unmount()
    }
  })

  it('emits UTF-16 selections and preserves the focused range when highlighting changes', async () => {
    const { wrapper, view } = mountEditor()
    try {
      view.focus()
      view.dispatch({ selection: { anchor: 2, head: 6 } })
      expect(wrapper.emitted('update:modelValue')).toEqual([
        [{ text: 'give @s', selectionStart: 2, selectionEnd: 6 }],
      ])
      await wrapper.setProps({ syntaxTokens: new Uint8Array([7, 7, 7, 7]) })
      expect(view.state.selection.main).toMatchObject({ from: 2, to: 6 })
      expect(wrapper.findAll('.command-token').map((token) => token.text())).toEqual(['give'])
    } finally {
      wrapper.unmount()
    }
  })

  it('keeps syntax on both sides of an edit until the new token snapshot arrives', () => {
    const { wrapper, view } = mountEditor()
    try {
      view.dispatch({ changes: { from: 5, insert: '你🙂' }, selection: { anchor: 8 } })
      expect(view.state.doc.toString()).toBe('give 你🙂@s')
      expect(wrapper.findAll('.command-token').map((token) => token.text())).toEqual([
        'give',
        '@',
        's',
      ])
      expect(wrapper.emitted('update:modelValue')).toEqual([
        [{ text: 'give 你🙂@s', selectionStart: 8, selectionEnd: 8 }],
      ])
    } finally {
      wrapper.unmount()
    }
  })
})
