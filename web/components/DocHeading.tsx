import { ChevronRight } from 'lucide-react'
import Link from 'next/link'

interface DocHeadingProps {
  title: string
  section: 'Reference' | 'Guides'
  description?: string
}

export default function DocHeading({ title, section, description }: DocHeadingProps) {
  return (
    <header className="doc-heading">
      <nav aria-label="Breadcrumb" className="flex items-center gap-1.5 text-sm text-muted">
        <Link href="/" className="hover:text-accent">Docs</Link>
        <ChevronRight size={14} aria-hidden="true" />
        <Link href={section === 'Reference' ? '/#reference' : '/#guides'} className="hover:text-accent">
          {section}
        </Link>
      </nav>
      <h1 data-cy="page-heading" className="mt-4 font-serif text-5xl leading-none tracking-tight sm:text-6xl">
        {title}
      </h1>
      {description && <p className="mt-3 max-w-prose text-lg leading-relaxed text-muted">{description}</p>}
    </header>
  )
}
