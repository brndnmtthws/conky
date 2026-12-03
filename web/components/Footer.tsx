import Link from 'next/link'
import CopyleftIcon from './CopyleftIcon'
import { buildMeta } from '../utils/build-meta'

const Footer: React.FunctionComponent = () => {
  const { date, gitHash } = buildMeta
  const formattedDate = date
    ? new Date(date).toLocaleString('en-US', {
        dateStyle: 'short',
        timeStyle: 'medium',
        timeZone: 'UTC',
      })
    : null

  return (
    <footer className="site-shell flex items-center border-t border-line py-6 text-muted">
      <div className="pr-3">
        <CopyleftIcon width={20} height={20} />
      </div>
      <div className="font-sans text-xs">
        <p>
          2027 Conky developers
          {formattedDate && `, updated ${formattedDate}`}
          {gitHash && (
            <>
              {' '}
              <Link
                target="_blank"
                href={`https://github.com/brndnmtthws/conky/commit/${gitHash}`}
                className="hover:text-accent"
              >
                {`(${gitHash})`}
              </Link>
            </>
          )}
        </p>
      </div>
    </footer>
  )
}

export default Footer
