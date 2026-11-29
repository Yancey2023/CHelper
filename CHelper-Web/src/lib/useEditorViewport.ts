import { useEventListener } from '@vueuse/core'
import { onBeforeUnmount, onMounted } from 'vue'
import type { ShallowRef } from 'vue'

const MIN_KEYBOARD_INSET = 96
const KEYBOARD_OPEN_TIMEOUT = 650
const VIEWPORT_SETTLE_DELAY = 64

export function useEditorViewport(
  appFrame: Readonly<ShallowRef<HTMLDivElement | null>>,
  commandFooter: Readonly<ShallowRef<HTMLElement | null>>,
) {
  const viewport = window.visualViewport
  const keyboardInsets = new Map<number, number>()
  let viewportBeforeTap: { width: number; height: number } | undefined
  let openingTimer: number | undefined
  let actualInset = 0
  let previewInset = 0
  let footerAnimation: Animation | undefined

  function cancelOpening(): void {
    window.clearTimeout(openingTimer)
    openingTimer = undefined
    footerAnimation?.cancel()
    footerAnimation = undefined
  }

  function animatePreview(from: string, to: string, timing: KeyframeAnimationOptions): void {
    footerAnimation = commandFooter.value?.animate(
      [from, to].map((inset) => ({ transform: `translateY(calc(-1 * ${inset}))` })),
      timing,
    )
  }

  function finishKeyboardOpening(): void {
    if (openingTimer === undefined) {
      return
    }

    const progress = footerAnimation?.effect?.getComputedTiming().progress ?? 0
    const remaining = Math.max(0, previewInset - actualInset) * progress
    cancelOpening()
    if (remaining > 1) {
      animatePreview(`${remaining}px`, '0px', { duration: 120, easing: 'ease-out' })
    }
  }

  function updateVisualViewport(): void {
    const frame = appFrame.value
    if (!frame || !viewport) {
      return
    }

    const { width, height, offsetTop, scale } = viewport
    // 只在浏览器未同步收缩布局视口时补偿，并保留用户的双指缩放。
    const needsFallback =
      scale === 1 && height > 0 && height < document.documentElement.clientHeight - 1
    frame.style.setProperty('--visual-viewport-height', needsFallback ? `${height}px` : '')
    frame.style.setProperty('--visual-viewport-top', needsFallback ? `${offsetTop}px` : '')

    if (viewportBeforeTap && (scale !== 1 || width !== viewportBeforeTap.width)) {
      viewportBeforeTap = undefined
      cancelOpening()
    }
    actualInset = viewportBeforeTap ? Math.max(0, viewportBeforeTap.height - height) : 0
    if (openingTimer !== undefined) {
      frame.style.setProperty('--keyboard-actual-inset', `${actualInset}px`)
    }
    if (openingTimer === undefined || !viewportBeforeTap) {
      return
    }

    const heightBeforeTap = viewportBeforeTap.height
    if (actualInset >= MIN_KEYBOARD_INSET) {
      // 视口如有逐帧更新，等几何数据稳定后再记住键盘高度。
      window.clearTimeout(openingTimer)
      openingTimer = window.setTimeout(() => {
        const settledInset = heightBeforeTap - viewport.height
        if (settledInset >= MIN_KEYBOARD_INSET) {
          keyboardInsets.set(width, settledInset)
        }
        finishKeyboardOpening()
      }, VIEWPORT_SETTLE_DELAY)
    }
  }

  function onEditorTap(event: PointerEvent): void {
    const frame = appFrame.value
    if (
      event.pointerType !== 'touch' ||
      !event.isPrimary ||
      !frame ||
      !viewport ||
      viewport.scale !== 1
    ) {
      return
    }

    const { width, height } = viewport
    const keyboardAlreadyOpen =
      viewportBeforeTap?.width === width && viewportBeforeTap.height - height >= MIN_KEYBOARD_INSET
    if (openingTimer !== undefined || keyboardAlreadyOpen) {
      return
    }
    viewportBeforeTap = { width, height }
    if (window.matchMedia('(prefers-reduced-motion: reduce)').matches) {
      return
    }

    // 一些浏览器只在软键盘动画结束后报告视口高度。先按估计值上移，真实高度始终限制布局。
    const inset = keyboardInsets.get(width) ?? Math.min(320, height * 0.42)
    previewInset = Math.min(inset, height / 2)
    actualInset = 0
    cancelOpening()
    frame.style.setProperty('--keyboard-actual-inset', '0px')
    // 预览只移动带有遮罩的页脚，真实视口改变时才重新布局补全列表。
    animatePreview('0px', `max(0px, ${previewInset}px - var(--keyboard-actual-inset))`, {
      delay: 55,
      duration: 250,
      easing: 'cubic-bezier(0.25, 0.35, 0.25, 1)',
      fill: 'forwards',
    })
    openingTimer = window.setTimeout(finishKeyboardOpening, KEYBOARD_OPEN_TIMEOUT)
  }

  onMounted(updateVisualViewport)
  onBeforeUnmount(cancelOpening)
  useEventListener(viewport, ['resize', 'scroll'], updateVisualViewport, { passive: true })

  return { onEditorTap, finishKeyboardOpening }
}
