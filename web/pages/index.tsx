import { ArrowDownToLine, ArrowRight, BookOpen, Braces, SlidersHorizontal, Terminal } from 'lucide-react'
import Link from 'next/link'
import { getDocuments } from '../utils/mdx-utils'
import type { Document } from '../utils/mdx-utils'
import Layout from '../components/Layout'
import SEO from '../components/SEO'

const pages = [
  {
    slug: '/variables',
    title: 'Variables',
    desc: 'Display system stats, text, bars, and graphs in your widget.',
    icon: Braces,
  },
  {
    slug: '/config_settings',
    title: 'Configuration settings',
    desc: 'Control placement, appearance, refresh rate, and how Conky renders.',
    icon: SlidersHorizontal,
  },
  {
    slug: '/lua',
    title: 'Lua API',
    desc: 'Extend Conky with Lua hooks and draw your own widgets.',
    icon: Terminal,
  },
]

const exampleMetrics = [
  { name: 'CPU', value: 24, color: 'bg-violet-300' },
  { name: 'Memory', value: 61, color: 'bg-emerald-300' },
  { name: 'Disk', value: 38, color: 'bg-sky-300' },
]

function MonitorExample() {
  return (
    <figure className="w-full min-w-0 max-w-sm justify-self-center">
      <div className="rounded-2xl border border-white/15 bg-[#191829] font-mono shadow-2xl shadow-black/30">
        <div className="flex items-center justify-between gap-3 border-b border-white/10 px-4 py-3 text-xs text-violet-200 sm:px-5">
          <div className="flex items-center gap-2">
            <Terminal size={16} aria-hidden="true" />
            conky.conf
          </div>
          <span className="text-violet-300/80">Sample widget</span>
        </div>
        <dl className="grid gap-5 px-4 py-5 sm:px-5">
          {exampleMetrics.map(({ name, value, color }) => (
            <div key={name} className="relative grid grid-cols-[1fr_auto] items-center gap-x-4 pb-3">
              <dt className="text-sm text-violet-100">{name}</dt>
              <dd className="text-sm font-medium tabular-nums text-white">
                {value}%
                <span aria-hidden="true" className="absolute inset-x-0 bottom-0 h-1.5 rounded-full bg-white/10">
                  <span className={`block h-full rounded-full ${color}`} style={{ width: `${value}%` }} />
                </span>
              </dd>
            </div>
          ))}
        </dl>
      </div>
    </figure>
  )
}

interface IndexProps {
  documents: Document[]
}

export default function Index({ documents }: IndexProps) {
  return (
    <Layout>
      <SEO title="Conky" description="Conky documentation" />
      <main className="site-shell space-y-12 pb-5 sm:space-y-16">
        <section className="site-hero grid gap-9 rounded-[1.75rem] px-6 py-10 sm:px-10 sm:py-12 lg:grid-cols-[1.1fr_1fr] lg:items-center lg:gap-12 lg:px-14 lg:py-16">
          <div className="min-w-0">
            <p className="eyebrow text-emerald-300">Lightweight system monitor</p>
            <h1 className="mt-5 font-serif text-[clamp(2.8rem,7vw,5.25rem)] leading-[0.94] tracking-[-0.045em]">
              Your desktop,<br />
              <span className="text-violet-200">at a glance.</span>
            </h1>
            <p className="mt-5 max-w-md text-base leading-relaxed text-violet-100/85 sm:text-lg">
              Conky puts the system stats you care about on your desktop. Choose what to display,
              then make it look the way you want.
            </p>
            <div className="mt-7 flex flex-wrap gap-3">
              <Link href="/documents/quick-start" className="hero-action bg-emerald-300 text-emerald-950 hover:bg-emerald-200">
                Quick start <ArrowRight size={17} aria-hidden="true" />
              </Link>
              <a href="https://github.com/brndnmtthws/conky/releases/latest" className="hero-action border border-white/20 text-white hover:bg-white/10">
                <ArrowDownToLine size={17} aria-hidden="true" /> Download Conky
              </a>
            </div>
          </div>
          <MonitorExample />
        </section>

        <section id="reference" aria-labelledby="reference-title" className="scroll-mt-32">
          <p className="eyebrow text-accent">Documentation</p>
          <h2 id="reference-title" className="section-title">Reference</h2>
          <div className="mt-5 grid gap-3 md:grid-cols-3">
            {pages.map(({ slug, title, desc, icon: Icon }) => (
              <Link key={slug} href={slug} className="surface-link group flex flex-col items-start gap-4 p-5">
                <div className="flex w-full items-center justify-between">
                  <span className="grid size-10 place-items-center rounded-xl bg-tint text-accent">
                    <Icon size={20} aria-hidden="true" />
                  </span>
                  <ArrowRight size={19} aria-hidden="true" className="text-muted group-hover:text-accent" />
                </div>
                <div>
                  <h3 className="text-lg font-semibold tracking-tight">{title}</h3>
                  <p className="mt-1 text-sm leading-relaxed text-muted">{desc}</p>
                </div>
              </Link>
            ))}
          </div>
        </section>

        <section id="guides" aria-labelledby="guides-title" className="scroll-mt-32">
          <p className="eyebrow text-accent">Practical help</p>
          <h2 id="guides-title" className="section-title">Guides &amp; community</h2>
          <div className="mt-5 grid gap-3 sm:grid-cols-2">
            {documents.map(({ filePath, data }) => (
              <Link
                key={filePath}
                href={`/documents/${filePath.replace(/\.mdx?$/, '')}`}
                className="surface-link group flex items-start gap-4 p-4 sm:p-5"
              >
                <BookOpen size={20} aria-hidden="true" className="mt-0.5 shrink-0 text-accent" />
                <div className="grow">
                  <h3 className="font-semibold">{data.title ?? 'Untitled'}</h3>
                  <p className="mt-1 text-sm text-muted">{data.description}</p>
                </div>
                <ArrowRight size={18} aria-hidden="true" className="shrink-0 text-muted group-hover:text-accent" />
              </Link>
            ))}
            <a href="https://github.com/brndnmtthws/conky/wiki" className="surface-link group flex items-start gap-4 p-4 sm:p-5">
              <BookOpen size={20} aria-hidden="true" className="mt-0.5 shrink-0 text-accent" />
              <div className="grow">
                <h3 className="font-semibold">Community wiki</h3>
                <p className="mt-1 text-sm text-muted">Installation help, shared configs, and FAQs.</p>
              </div>
              <ArrowRight size={18} aria-hidden="true" className="shrink-0 text-muted group-hover:text-accent" />
            </a>
          </div>
        </section>
      </main>
    </Layout>
  )
}

export function getStaticProps() {
  const documents = getDocuments()

  return { props: { documents } }
}
