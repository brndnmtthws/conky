import Layout from '../components/Layout'
import SEO from '../components/SEO'
import { getVariables, filterDesc } from '../utils/doc-utils'
import type { Documentation } from '../utils/doc-utils'
import Docs from '../components/Docs'
import DocHeading from '../components/DocHeading'

export interface VariablesProps {
  variables: Documentation
}

export default function Variables(props: VariablesProps) {
  return (
    <Layout>
      <SEO
        title="Conky – Variables"
        description="Conky object variables documentation"
      />
      <main className="site-shell">
        <div className="reading-shell">
          <DocHeading title="Variables" section="Reference" />
          <Docs docs={props.variables} braces={true} assign={false} />
        </div>
      </main>
    </Layout>
  )
}

export function getStaticProps() {
  const variables = filterDesc(getVariables())

  return { props: { variables } }
}
