// SPDX-License-Identifier: GPL-3.0-only

import { Check, Copy } from 'lucide-react'
import { useEffect, useState } from 'react'

const shellLanguages = { sh: true, bash: true, zsh: true, shell: true, 'shell-session': true }
const copyConfirmationMs = 2_000

function ShellCommands({ code }: { code: string }) {
  const lines = code.split('\n')

  return lines.map((line, index) => (
    <span key={index}>
      {index > 0 && '\n'}
      {line.trim() && (
        <span aria-hidden="true" className="inline-block w-[2ch] select-none text-slate-400">
          {!lines[index - 1]?.endsWith('\\') && '$'}
        </span>
      )}
      {line}
    </span>
  ))
}

function CopyCodeControl({ code }: { code: string }) {
  const [feedback, setFeedback] = useState<{ result: 'copied' | 'failed' }>()
  const copied = feedback?.result === 'copied'
  const failed = feedback?.result === 'failed'
  const Icon = copied ? Check : Copy

  useEffect(() => {
    if (feedback?.result !== 'copied') {
      return
    }
    const reset = window.setTimeout(() => setFeedback(undefined), copyConfirmationMs)
    return () => window.clearTimeout(reset)
  }, [feedback])

  async function copyCode() {
    try {
      await navigator.clipboard.writeText(code)
      setFeedback({ result: 'copied' })
    } catch {
      setFeedback({ result: 'failed' })
    }
  }

  return (
    <>
      <button
        type="button"
        aria-label="Copy code"
        title="Copy code"
        className="mr-1.5 mt-1.5 grid size-9 place-items-center self-start rounded-md text-slate-200 hover:bg-white/10 hover:text-white focus-visible:outline-white"
        onClick={() => {
          void copyCode()
        }}
      >
        <Icon size={17} aria-hidden="true" className={copied ? 'text-green-400' : undefined} />
      </button>
      <span role="status" className={failed ? 'col-span-2 px-3 pb-2 text-xs text-slate-200' : 'sr-only'}>
        {copied && 'Copied to clipboard'}
        {failed && "Couldn't copy. Select the code and copy it manually."}
      </span>
    </>
  )
}

export default function CodeBlock({ code, language }: { code: string; language?: string }) {
  return (
    <div className="my-5 grid min-w-0 grid-cols-[minmax(0,1fr)_auto] rounded-lg bg-(--tw-prose-pre-bg)">
      <pre className="m-0! bg-transparent! pr-1!">
        <code className={language ? `language-${language}` : undefined}>
          {language && Object.hasOwn(shellLanguages, language) ? <ShellCommands code={code} /> : code}
        </code>
      </pre>
      <CopyCodeControl code={code} />
    </div>
  )
}
