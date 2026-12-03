// SPDX-License-Identifier: GPL-3.0-only

import parse, { Element, Text } from 'html-react-parser'
import type { HTMLReactParserOptions } from 'html-react-parser'
import { CircleCheck, CircleX } from 'lucide-react'
import type { ReactNode } from 'react'
import CodeBlock from './CodeBlock'

const parseOptions: HTMLReactParserOptions = {
  replace(node) {
    if (node instanceof Element && node.name === 'pre') {
      const code = node.children[0]
      if (code instanceof Element && code.name === 'code' && code.children.length === 1) {
        const text = code.children[0]
        if (text instanceof Text) {
          const language = code.attribs.class?.match(/^language-(\S+)$/)?.[1]
          // Markdown adds a line break after the last line of each fence.
          return <CodeBlock code={text.data.replace(/\n$/, '')} language={language} />
        }
      }
    }

    // Keep support markers plain text in YAML and man pages.
    if (!(node instanceof Text) || !/[✅❌]/.test(node.data)) {
      return
    }
    return (
      <>
        {node.data.split(/([✅❌])/).map((part, i) => {
          if (part !== '✅' && part !== '❌') {
            return part
          }
          const supported = part === '✅'
          const Icon = supported ? CircleCheck : CircleX
          const color = supported ? 'text-green-600 dark:text-green-400' : 'text-red-600 dark:text-red-400'
          return (
            <Icon
              key={i}
              size={18}
              aria-label={supported ? 'Supported' : 'Not supported'}
              className={`inline-block align-middle ${color}`}
            />
          )
        })}
      </>
    )
  },
}

type DocProseProps = {
  html: string
  className: string
  children?: ReactNode
}

export default function DocProse({ html, className, children }: DocProseProps) {
  return (
    <div className={`doc-prose prose ${className}`}>
      {parse(html, parseOptions)}
      {children}
    </div>
  )
}
