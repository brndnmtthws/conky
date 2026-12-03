import { Activity, GitFork } from 'lucide-react'
import Link from 'next/link'
import { useRouter } from 'next/router'
import ThemeSwitcher from './ThemeSwitcher'

import Search from './Search'

type HeaderProps = {
  name: string
  setDarkMode: (state: boolean) => void
}

const sections = [
  { href: '/documents/quick-start', label: 'Quick start' },
  { href: '/variables', label: 'Variables' },
  { href: '/config_settings', label: 'Settings' },
  { href: '/lua', label: 'Lua API' },
]

export default function Header({ name, setDarkMode }: HeaderProps) {
  const { pathname, query } = useRouter()
  const activePath =
    pathname === '/documents/[slug]' && typeof query.slug === 'string'
      ? `/documents/${query.slug}`
      : pathname

  return (
    <header className="border-b border-line bg-panel/95 backdrop-blur-md">
      <div className="site-shell grid grid-cols-[1fr_auto] items-center gap-x-4 md:grid-cols-[auto_1fr_auto] md:gap-x-8">
        <Link href="/" data-cy="top-link" className="col-start-1 row-start-1 inline-flex w-fit items-center gap-2.5 py-3 text-xl font-semibold tracking-tight">
          <span className="grid size-8 place-items-center rounded-lg bg-tint text-accent">
            <Activity size={20} aria-hidden="true" />
          </span>
          {name}
        </Link>
        <nav aria-label="Documentation" className="col-span-2 row-start-2 flex flex-wrap gap-1 pb-2 md:col-span-1 md:col-start-2 md:row-start-1 md:pb-0">
          {sections.map(({ href, label }) => (
            <Link
              key={href}
              href={href}
              aria-current={activePath === href ? 'page' : undefined}
              className="whitespace-nowrap rounded-lg px-2.5 py-2 text-sm font-medium text-muted hover:bg-tint hover:text-accent aria-[current=page]:bg-tint aria-[current=page]:text-accent sm:px-3"
            >
              {label}
            </Link>
          ))}
        </nav>
        <div className="col-start-2 row-start-1 flex items-center gap-1 md:col-start-3">
          <Search />
          <a href="https://github.com/brndnmtthws/conky" className="icon-control" aria-label="Conky on GitHub" title="Conky on GitHub">
            <GitFork size={19} aria-hidden="true" />
          </a>
          <ThemeSwitcher setDarkMode={setDarkMode} />
        </div>
      </div>
    </header>
  )
}
