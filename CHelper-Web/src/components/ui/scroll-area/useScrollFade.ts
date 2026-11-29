import { useEventListener, useResizeObserver } from '@vueuse/core'
import { shallowRef, type CSSProperties, type Ref } from 'vue'

export function useScrollFade(
  viewport: Readonly<Ref<HTMLElement | null | undefined>>,
  content: Readonly<Ref<HTMLElement | null | undefined>>,
) {
  if (globalThis.CSS?.supports('animation-timeline: scroll()')) return

  const fadeStyle = shallowRef<CSSProperties>({
    '--scroll-fade-t-size': '0px',
    '--scroll-fade-b-size': '0px',
  })

  function updateFade(): void {
    const element = viewport.value
    if (!element) return

    const { scrollTop, scrollHeight, clientHeight } = element
    const above = Math.max(0, scrollTop)
    const below = Math.max(0, scrollHeight - clientHeight - scrollTop)
    fadeStyle.value = {
      '--scroll-fade-t-size': `min(var(--scroll-fade-size), ${above}px)`,
      '--scroll-fade-b-size': `min(var(--scroll-fade-size), ${below}px)`,
    }
  }

  useEventListener(viewport, 'scroll', updateFade, { passive: true })
  useResizeObserver([viewport, content], updateFade)
  return fadeStyle
}
