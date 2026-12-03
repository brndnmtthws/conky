import Layout from '../components/Layout'
import SEO from '../components/SEO'
import { getLua, filterDesc } from '../utils/doc-utils'
import type { Documentation } from '../utils/doc-utils'
import Docs from '../components/Docs'
import DocHeading from '../components/DocHeading'

export interface LuaProps {
  lua: Documentation
}

export default function Lua(props: LuaProps) {
  return (
    <Layout>
      <SEO title="Conky – Lua API" description="Conky Lua API documentation" />
      <main className="site-shell">
        <div className="reading-shell">
          <DocHeading title="Lua API" section="Reference" />
          <Docs docs={props.lua} braces={false} assign={false} />
        </div>
      </main>
    </Layout>
  )
}

export function getStaticProps() {
  const lua = filterDesc(getLua())

  return { props: { lua } }
}
