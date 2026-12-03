import { documentFilePaths, getDocumentBySlug } from '../../utils/mdx-utils'

import Layout from '../../components/Layout'
import DocHeading from '../../components/DocHeading'
import DocProse from '../../components/DocProse'
import SEO from '../../components/SEO'
import type { GetStaticProps } from 'next'

interface DocumentPageProps {
  slug: string
  source: string
  title: string
  description: string
}

export default function DocumentPage({ slug, source, title, description }: DocumentPageProps) {
  return (
    <Layout>
      <SEO title={title} description={description} />
      <main className="site-shell">
        <article className="reading-shell">
          <DocHeading title={title} section="Guides" description={description} />
          <DocProse key={slug} html={source} className="prose-lg" />
        </article>
      </main>
    </Layout>
  )
}

export const getStaticProps: GetStaticProps<DocumentPageProps, { slug: string }> = async ({ params }) => {
  if (!params) {
    return { notFound: true }
  }
  const { slug } = params
  const { source, data } = await getDocumentBySlug(slug)
  return {
    props: {
      slug,
      source,
      title: data.title ?? 'Untitled',
      description: data.description ?? '',
    },
  }
}

export const getStaticPaths = async () => {
  const paths = documentFilePaths
    // Remove file extensions for page paths
    .map((path) => path.replace(/\.mdx?$/, ''))
    // Map the path into the static paths object required by Next.js
    .map((slug) => ({ params: { slug } }))

  return {
    paths,
    fallback: false,
  }
}
