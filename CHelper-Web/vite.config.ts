import { fileURLToPath, URL } from 'node:url'

import { defineConfig } from 'vitest/config'
import tailwindcss from '@tailwindcss/vite'
import vue from '@vitejs/plugin-vue'
import { composeSyntaxPlugin } from './composeSyntaxPlugin.ts'

// https://vitejs.dev/config/
export default defineConfig({
  plugins: [composeSyntaxPlugin(), vue(), tailwindcss()],
  build: {
    rolldownOptions: {
      output: {
        codeSplitting: {
          groups: [{ name: 'command-editor', test: /[/\\]node_modules[/\\]@codemirror[/\\]/ }],
        },
      },
    },
  },
  test: {
    environment: 'jsdom',
    include: ['src/**/*.test.ts'],
  },
  resolve: {
    alias: {
      '@': fileURLToPath(new URL('./src', import.meta.url)),
    },
  },
  server: {
    host: '127.0.0.1',
    port: 3000,
  },
})
