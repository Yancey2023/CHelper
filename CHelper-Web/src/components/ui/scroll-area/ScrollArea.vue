<script setup lang="ts">
import type { ScrollAreaRootProps } from 'reka-ui'
import type { HTMLAttributes } from 'vue'
import { reactiveOmit } from '@vueuse/core'
import { cn } from 'cn'
import { ScrollAreaCorner, ScrollAreaRoot, ScrollAreaViewport } from 'reka-ui'
import { computed, useTemplateRef } from 'vue'
import ScrollBar from './ScrollBar.vue'
import { useScrollFade } from './useScrollFade'

const props = defineProps<ScrollAreaRootProps & { class?: HTMLAttributes['class'] }>()

const delegatedProps = reactiveOmit(props, 'class')
const scrollViewport = useTemplateRef<InstanceType<typeof ScrollAreaViewport>>('scrollViewport')
const viewport = computed(() => scrollViewport.value?.viewportElement)
const content = computed(() => {
  const element = viewport.value?.firstElementChild
  return element instanceof HTMLElement ? element : undefined
})
const fadeStyle = useScrollFade(viewport, content)
</script>

<template>
  <ScrollAreaRoot
    data-slot="scroll-area"
    v-bind="delegatedProps"
    :class="cn('relative', props.class)"
  >
    <slot name="viewport">
      <ScrollAreaViewport
        ref="scrollViewport"
        data-slot="scroll-area-viewport"
        class="scroll-fade-y scroll-fade-4 size-full rounded-[inherit] transition-[color,box-shadow] outline-none [--scroll-fade-reveal:16px] focus-visible:ring-3 focus-visible:ring-ring/50 focus-visible:outline-1"
        :style="fadeStyle"
      >
        <slot />
      </ScrollAreaViewport>
    </slot>
    <ScrollBar />
    <ScrollAreaCorner />
  </ScrollAreaRoot>
</template>
