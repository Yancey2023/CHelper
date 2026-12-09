<script setup lang="ts">
import { CircleAlert, Copy } from '@lucide/vue'
import { useColorMode } from '@vueuse/core'
import { ListboxContent, ListboxRoot, ListboxVirtualizer } from 'reka-ui'
import { useTemplateRef, watch } from 'vue'
import { toast } from 'vue-sonner'
import { ALL_BRANCH, ALL_BRANCH_CHINESE } from '@/core/CPackManager'
import Editor from '@/components/Editor.vue'
import EditorMenu from '@/components/EditorMenu.vue'
import IcpFooter from '@/components/IcpFooter.vue'
import SuggestionOption from '@/components/SuggestionOption.vue'
import { Alert, AlertDescription, AlertTitle } from '@/components/ui/alert'
import { Button } from '@/components/ui/button'
import { Card } from '@/components/ui/card'
import { ScrollArea, VirtualScrollViewport } from '@/components/ui/scroll-area'
import { Separator } from '@/components/ui/separator'
import { Toaster } from '@/components/ui/sonner'
import { useCommandAnalysis } from '@/lib/useCommandAnalysis'
import { useEditorViewport } from '@/lib/useEditorViewport'
import { useSuggestionAudio } from '@/lib/useSuggestionAudio'

const appFrame = useTemplateRef<HTMLDivElement>('appFrame')
const commandEditor = useTemplateRef<InstanceType<typeof Editor>>('commandEditor')
const commandFooter = useTemplateRef<HTMLElement>('commandFooter')
const { onEditorTap, finishKeyboardOpening } = useEditorViewport(appFrame, commandFooter)

const branchOptions = ALL_BRANCH.map((value, index) => ({
  value,
  label: ALL_BRANCH_CHINESE[index],
}))
const failureTitles = {
  load: 'CHelper 内核加载失败',
  analyze: '命令分析失败',
  suggestions: '读取补全建议失败',
  apply: '应用补全失败',
}
const { store: theme, state: effectiveTheme } = useColorMode({
  storageKey: 'chelper-web-theme',
})
const {
  activeBranch,
  failure,
  structure,
  paramHint,
  errorReason,
  suggestions,
  editorValue,
  syntaxTokens,
  loadBranch,
  retryLoad,
  onEditorValueChanged,
  applySuggestion,
} = useCommandAnalysis()
const { audioPreview, toggleAudio, seekAudio, releaseAudio } = useSuggestionAudio(() =>
  toast.error('无法试听该音频'),
)
watch(suggestions, releaseAudio)

async function onSuggestionClick(which: number): Promise<void> {
  const completionList = document.activeElement?.closest('[role=listbox]')
  const original = editorValue.value
  const applied = applySuggestion(which)
  commandEditor.value?.focus()
  const edit = await applied
  if (!edit || original.text !== editorValue.value.text) return
  commandEditor.value?.applyCompletion(edit)
  if (
    document.activeElement === document.body ||
    completionList?.contains(document.activeElement)
  ) {
    commandEditor.value?.focus()
  }
}

async function copy(): Promise<void> {
  try {
    await navigator.clipboard.writeText(editorValue.value.text)
    toast.dismiss('copy-command')
  } catch (reason) {
    toast.error('复制失败', { id: 'copy-command', description: String(reason) })
  }
}
</script>

<template>
  <div ref="appFrame" class="app-frame">
    <header class="command-info">
      <ScrollArea type="auto" class="command-info-scroll">
        <div class="command-info-content">
          <Card class="gap-0 p-(--card-padding) wrap-break-word whitespace-pre-wrap ring-inset">
            {{ structure }}
          </Card>
          <Card
            class="gap-0 p-(--card-padding) wrap-break-word whitespace-pre-wrap text-muted-foreground ring-inset"
          >
            {{ paramHint }}
          </Card>
          <Alert
            v-if="errorReason"
            variant="destructive"
            class="p-(--card-padding) wrap-break-word whitespace-pre-wrap ring-inset"
          >
            {{ errorReason }}
          </Alert>
          <Alert v-if="failure" variant="destructive" class="p-(--card-padding) ring-inset">
            <CircleAlert aria-hidden="true" />
            <AlertTitle>{{ failureTitles[failure.operation] }}</AlertTitle>
            <AlertDescription class="wrap-anywhere">
              <p class="whitespace-pre-wrap">{{ failure.message }}</p>
              <p v-if="failure.operation === 'load'">可以重试，或在底栏切换资源分支。</p>
              <p v-else>重试会重新加载内核，并保留当前命令。</p>
              <Button
                type="button"
                size="sm"
                variant="outline"
                class="mt-1 w-fit"
                @click="retryLoad"
              >
                重试
              </Button>
            </AlertDescription>
          </Alert>
        </div>
      </ScrollArea>
      <Separator />
    </header>

    <main class="min-h-0">
      <ScrollArea v-if="suggestions" :key="suggestions.revision" type="auto" class="h-full">
        <template #viewport>
          <ListboxRoot class="h-full">
            <ListboxContent aria-label="命令补全" as-child>
              <VirtualScrollViewport class="suggestion-viewport">
                <ListboxVirtualizer
                  v-slot="{ option, virtualizer }"
                  :options="suggestions.indices"
                  :estimate-size="76"
                  :overscan="4"
                  :text-content="suggestions.cachedTitle"
                >
                  <SuggestionOption
                    :index="option"
                    :suggestion="suggestions.read(option)"
                    :measure="virtualizer.measureElement"
                    :audio-state="audioPreview?.index === option ? audioPreview : undefined"
                    :gap-after="option < suggestions.indices.length - 1"
                    @apply="onSuggestionClick"
                    @audio="toggleAudio"
                    @seek-audio="seekAudio"
                  />
                </ListboxVirtualizer>
              </VirtualScrollViewport>
            </ListboxContent>
          </ListboxRoot>
        </template>
      </ScrollArea>
    </main>

    <footer ref="commandFooter" class="command-footer">
      <div class="below">
        <EditorMenu
          v-model:theme="theme"
          :branches="branchOptions"
          :active-branch="activeBranch"
          @select-branch="loadBranch"
        />
        <Editor
          ref="commandEditor"
          :model-value="editorValue"
          :syntax-tokens="syntaxTokens"
          :dark="effectiveTheme === 'dark'"
          @update:modelValue="onEditorValueChanged"
          @pointerup="onEditorTap"
          @focusout="finishKeyboardOpening"
        />
        <Button
          type="button"
          variant="outline"
          size="icon"
          class="h-auto w-[38px] rounded-full"
          aria-label="复制"
          title="复制"
          @click="copy"
        >
          <Copy class="size-[18px]" aria-hidden="true" />
        </Button>
      </div>
      <IcpFooter />
    </footer>
  </div>
  <Toaster
    :theme="effectiveTheme"
    position="top-right"
    close-button
    container-aria-label="通知"
    :toast-options="{ closeButtonAriaLabel: '关闭复制提示' }"
  />
</template>

<style scoped>
.app-frame {
  --component-gap: 0.5rem;
  --card-padding: 0.75rem;
  /* 为 shadcn 的 w-2.5 滚动条留出轨道宽度及卡片间距。 */
  --scrollbar-gutter: calc(var(--component-gap) + var(--spacing) * 2.5);

  position: fixed;
  inset: var(--visual-viewport-top, 0px) 0 auto;
  display: grid;
  height: 100vh;
  height: 100dvh;
  max-height: var(--visual-viewport-height, none);
  max-height: min(100dvh, var(--visual-viewport-height, 100dvh));
  grid-template-rows: fit-content(50%) minmax(0, 1fr) auto;
  gap: var(--component-gap);
  padding: var(--component-gap);
  overflow: clip;
}

.command-info,
.command-info-content,
.command-footer {
  display: grid;
  gap: var(--component-gap);
  min-width: 0;
}

.command-info {
  min-height: 0;
  grid-template-rows: minmax(0, 1fr) auto;
  grid-template-columns: minmax(0, 1fr);
}

.command-info-scroll :deep([data-slot='scroll-area-viewport']) {
  overscroll-behavior-y: contain;
}

.command-info-scroll:has(> [data-slot='scroll-area-scrollbar']) .command-info-content {
  padding-inline-end: var(--scrollbar-gutter);
}

.command-footer {
  position: relative;
  z-index: 1;
  background: var(--background);
  box-shadow: 0 calc(-1 * var(--component-gap)) var(--background);
}

/* 键盘预览期间随页脚一起盖住下方内容，页面会裁掉视口之外的部分。 */
.command-footer::after {
  content: '';
  position: absolute;
  inset: 100% 0 auto;
  height: 50vh;
  height: 50dvh;
  background: var(--background);
}

.suggestion-viewport {
  container: suggestion-list / size;
  padding-inline-end: var(--scrollbar-gutter);
  overscroll-behavior-y: contain;
}

.below {
  display: grid;
  grid-template-columns: auto minmax(0, 1fr) auto;
  gap: var(--component-gap);
}
</style>
