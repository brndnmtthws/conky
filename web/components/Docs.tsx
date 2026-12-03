import type { Documentation } from '../utils/doc-utils'
import { Link as LinkIcon, CircleCheck, CircleX } from 'lucide-react'
import type { MouseEvent, MouseEventHandler } from 'react'
import { Fragment, useCallback, useEffect } from 'react'
import parse from 'html-react-parser'
import type { HTMLReactParserOptions, DOMNode } from 'html-react-parser'
import Router from 'next/router'
import styles from './Docs.module.css'
import Link from 'next/link'

export interface DocsProps {
  docs: Documentation
  braces: boolean
  assign: boolean
}

// Support tables (e.g. the nvidia variable) use ✅ / ❌ emoji. Swap them for
// lucide icons at render time while keeping the YAML/man page plain text.
const parseOptions: HTMLReactParserOptions = {
  replace: (node: DOMNode) => {
    if (!('data' in node) || !/[✅❌]/.test(node.data)) return
    return (
      <>
        {node.data.split(/([✅❌])/).map((part, i) => {
          if (part === '✅') {
            return (
              <CircleCheck
                key={i}
                size={18}
                aria-label="Supported"
                className="inline-block align-middle text-green-600 dark:text-green-400"
              />
            )
          }
          if (part === '❌') {
            return (
              <CircleX
                key={i}
                size={18}
                aria-label="Not supported"
                className="inline-block align-middle text-red-600 dark:text-red-400"
              />
            )
          }
          return <Fragment key={i}>{part}</Fragment>
        })}
      </>
    )
  },
}

export default function Docs({ docs, braces, assign }: DocsProps) {
  // Center short entries and keep the top of tall entries below the sticky header.

  const focusEntry = useCallback((el: Element) => {
    const prev: HTMLElement | null = document.querySelector('[data-target]')
    if (prev !== el) {
      if (prev) {
        prev.removeAttribute('data-target')
      }
      el.setAttribute('data-target', '')
    }

    // Always bring the entry back into view, even when search selects the
    // current hash again after the reader has scrolled away.
    requestAnimationFrame(() => {
      const bounds = el.getBoundingClientRect()
      // Element.scrollIntoView({block: "center"}) was VERY inconsistent; here goes a manual implementation:
      const marginTop = Number(window.getComputedStyle(el).scrollMarginTop.slice(0,-2))
      const fits = bounds.height <= (window.innerHeight - marginTop) * /* allowance: */ 0.8
      const elPosY = window.scrollY + bounds.top
      if (!fits) {
        window.scrollTo(window.scrollX, elPosY - marginTop)
      } else {
        window.scrollTo(window.scrollX, elPosY - (window.innerHeight - bounds.height) / 2)
      }
    })
  }, [])

  const focusHash = useCallback(
    (ev?: unknown) => {
      if (ev instanceof /* SVG or HTML */ Element) {
        const target = ev.closest('[id]')
        if (target) {
          focusEntry(target)
          return
        }
      }

      const id = decodeURIComponent(window.location.hash.slice(1))
      const el = id && document.getElementById(id)
      if (el) focusEntry(el)
    },
    [focusEntry],
  )

  useEffect(() => {
    // Next's router.push (used by the search box) navigates via history
    // pushState, which doesn't emit a native `hashchange`. Bridge Next's own
    // event into focusHash so same-page jumps from search still focus the entry.
    window.addEventListener('hashchange', focusHash)
    Router.events.on('hashChangeComplete', focusHash)
    requestAnimationFrame(focusHash)
    return () => {
      window.removeEventListener('hashchange', focusHash)
      Router.events.off('hashChangeComplete', focusHash)
    }
  }, [focusHash])

  // Push removed settings to the bottom; everything else keeps its YAML order.
  const values = docs.values
    .map((doc, i) => ({ doc, i }))
    .sort(
      (a, b) =>
        Number(a.doc.status === 'removed') -
          Number(b.doc.status === 'removed') || a.i - b.i,
    )
    .map(({ doc }) => doc)

  return (
    <>
      {docs.desc_html && (
        <div className="doc-prose prose mb-7 max-w-none">
          {parse(docs.desc_html, parseOptions)}
        </div>
      )}
      <div className="grid gap-3">
        {values.map((doc) => {
          const handler = ((e: MouseEvent) => {
            e.preventDefault()
            history.pushState(null, '', `#${doc.name}`)
            focusHash(e.target)
          }) as MouseEventHandler<HTMLAnchorElement>

          return (
            <article
              key={doc.name}
              id={doc.name}
              aria-label={doc.name}
              className={`${styles['doc-entry']} min-w-0 scroll-mt-32 rounded-2xl border border-line bg-panel p-4 sm:p-6 md:scroll-mt-24`}
            >
              <div className="flex flex-wrap items-baseline gap-x-3 gap-y-2">
                <Link
                  href={`#${doc.name}`}
                  onClick={handler}
                  aria-label={`Link to ${doc.name}`}
                  className="shrink-0 self-center rounded text-muted hover:text-accent"
                >
                  <LinkIcon size={17} aria-hidden="true" />
                </Link>
                <h2 className="flex min-w-0 flex-wrap items-baseline font-mono text-muted">
                  {braces && (
                    <code>$&#123;</code>
                  )}
                  <Link
                    href={`#${doc.name}`}
                    onClick={handler}
                    data-anchor-name={doc.name}
                    className="rounded-md bg-tint px-1.5 font-semibold text-accent wrap-anywhere hover:underline"
                  >
                    <code>
                      {doc.name}
                    </code>
                  </Link>
                  {doc.args?.length > 0 && (
                    <>
                      {assign && <code className="px-1.5">=</code>}
                      {doc.args.map((arg) => (
                        <code
                          className="min-w-0 px-1.5 text-sm italic wrap-anywhere"
                          key={arg}
                        >
                          {arg}
                        </code>
                      ))}
                    </>
                  )}
                  {braces && (
                    <code>&#125;</code>
                  )}
                </h2>
                {doc.status === 'deprecated' && (
                  <span
                    className="align-middle rounded px-2 py-0.5 text-xs font-semibold uppercase tracking-wide bg-amber-200 text-amber-900 dark:bg-amber-900 dark:text-amber-200"
                    title={`This setting is deprecated${doc.deprecated_since ? ` since ${doc.deprecated_since}` : ''} and may be removed in a future release.`}
                  >
                    Deprecated
                    {doc.deprecated_since && ` since ${doc.deprecated_since}`}
                  </span>
                )}
                {doc.status === 'removed' && (
                  <span
                    className="align-middle rounded px-2 py-0.5 text-xs font-semibold uppercase tracking-wide bg-red-200 text-red-900 dark:bg-red-900 dark:text-red-200"
                    title={`This setting was removed${doc.removed_since ? ` in ${doc.removed_since}` : ''} and no longer has any effect.`}
                  >
                    Removed{doc.removed_since && ` in ${doc.removed_since}`}
                  </span>
                )}
              </div>
              <div className="doc-prose prose mt-3 max-w-none">
                {parse(doc.desc_html, parseOptions)}
                {typeof doc.default !== 'undefined' && (
                  <div className="mt-4 flex flex-wrap items-baseline gap-x-2">
                    <span className="eyebrow text-muted">Default</span>
                    <code>{doc.default}</code>
                  </div>
                )}
              </div>
            </article>
          )
        })}
      </div>
    </>
  )
}
