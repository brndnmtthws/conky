import Layout from '../components/Layout'
import SEO from '../components/SEO'
import {
  getConfigSettings,
  filterDesc,
} from '../utils/doc-utils'
import type { Documentation } from '../utils/doc-utils'
import Docs from '../components/Docs'
import DocHeading from '../components/DocHeading'

export interface ConfigSettingsProps {
  config_settings: Documentation
}

export default function ConfigSettings(props: ConfigSettingsProps) {
  return (
    <Layout>
      <SEO
        title="Conky – Config settings"
        description="Conky configuration settings"
      />
      <main className="site-shell">
        <div className="reading-shell">
          <DocHeading title="Configuration settings" section="Reference" />
          <Docs docs={props.config_settings} braces={false} assign={true} />
        </div>
      </main>
    </Layout>
  )
}

export function getStaticProps() {
  const config_settings = filterDesc(getConfigSettings())

  return { props: { config_settings } }
}
