import { Moon, Sun } from 'lucide-react'

type Props = {
  setDarkMode: (state: boolean) => void
}
export default function ThemeSwitcher({ setDarkMode }: Props) {
  return (
    <div className="flex rounded-lg border border-line bg-page p-0.5">
      <button
        type="button"
        aria-label="Use Dark Mode"
        title="Use Dark Mode"
        onClick={() => {
          setDarkMode(true)
        }}
        className="icon-control size-7 rounded-md dark:bg-tint dark:text-accent"
      >
        <Moon size={15} aria-hidden="true" />
      </button>

      <button
        type="button"
        aria-label="Use Light Mode"
        title="Use Light Mode"
        onClick={() => {
          setDarkMode(false)
        }}
        className="icon-control size-7 rounded-md bg-tint text-accent dark:bg-transparent dark:text-muted"
      >
        <Sun size={15} aria-hidden="true" />
      </button>
    </div>
  )
}
