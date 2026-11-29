<script setup lang="ts">
import { injectScrollAreaRootContext } from 'reka-ui'
import { onMounted, shallowRef, useTemplateRef, watch } from 'vue'
import { useScrollFade } from './useScrollFade'

const viewport = useTemplateRef<HTMLDivElement>('viewport')
const contentExtent = useTemplateRef<HTMLDivElement>('contentExtent')
const content = shallowRef<HTMLElement>()
const { onViewportChange, onContentChange } = injectScrollAreaRootContext()
// 虚拟列表重新测量行高后，总滚动长度也可能改变。
const fadeStyle = useScrollFade(viewport, contentExtent)

watch(contentExtent, (element) => {
  if (element) onContentChange(element)
})

onMounted(() => {
  const element = viewport.value
  if (!element) {
    return
  }

  // Reka 的虚拟列表使用直接父元素滚动，滚动条也需要监听同一个视口。
  onViewportChange(element)
  const child = element.firstElementChild
  if (child instanceof HTMLElement) content.value = child
  else onContentChange(element)
})
</script>

<template>
  <div
    ref="viewport"
    data-slot="scroll-area-viewport"
    class="virtual-viewport scroll-fade-y scroll-fade-4 size-full [--scroll-fade-reveal:16px]"
    :style="fadeStyle"
  >
    <slot />
    <Teleport v-if="content" :to="content">
      <!-- 观察尺寸与虚拟列表占位层一致、深度超过补全行的元素，使两次通知能在同一帧送达。 -->
      <div class="contents" inert aria-hidden="true">
        <div class="contents">
          <div ref="contentExtent" class="pointer-events-none invisible absolute inset-0" />
        </div>
      </div>
    </Teleport>
  </div>
</template>

<style scoped>
.virtual-viewport {
  overflow-x: hidden;
  overflow-y: auto;
  scrollbar-width: none;
}

.virtual-viewport::-webkit-scrollbar {
  display: none;
}
</style>
