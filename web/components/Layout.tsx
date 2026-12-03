import { useEffect, useState } from 'react'
import Footer from './Footer'
import Header from './Header'

interface LayoutProps {
  children: React.ReactNode
}

export default function Layout({ children }: LayoutProps) {
  const [darkMode, setDarkMode] = useState(
    () =>
      typeof document !== 'undefined' &&
      document.documentElement.classList.contains('dark')
  )

  useEffect(() => {
    if (darkMode) {
      document.documentElement.classList.add('dark')
      localStorage.setItem('theme', 'dark')
    } else {
      document.documentElement.classList.remove('dark')
      localStorage.setItem('theme', 'light')
    }
  }, [darkMode])

  useEffect(() => {
    const darkQuery = window.matchMedia('(prefers-color-scheme: dark)')
    const onChange = (event: MediaQueryListEvent) => {
      if (!window.localStorage.getItem('theme')) {
        setDarkMode(event.matches)
      }
    }

    darkQuery.addEventListener('change', onChange)

    return () => {
      darkQuery.removeEventListener('change', onChange)
    }
  }, [])

  return (
    <div className="flex min-h-screen flex-col">
      <div className="sticky top-0 z-20">
        <Header name="Conky" setDarkMode={setDarkMode} />
      </div>
      <div className="grow py-6 sm:py-9">{children}</div>
      <Footer />
    </div>
  )
}
