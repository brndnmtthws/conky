import fs from 'fs'
import path from 'path'
import matter from 'gray-matter'
import { unified } from 'unified'
import remarkGfm from 'remark-gfm'
import remarkParse from 'remark-parse'
import remarkRehype from 'remark-rehype'
import rehypeStringify from 'rehype-stringify'

const DOCUMENTS_PATH = path.join(process.cwd(), 'documents')

// documentFilePaths is the list of all mdx files inside the DOCUMENTS_PATH directory
export const documentFilePaths = fs
  .readdirSync(DOCUMENTS_PATH)
  // Only include md(x) files
  .filter((path) => /\.mdx?$/.test(path))

export interface DocumentData {
  title?: string
  description?: string
  indexWeight?: number
}

export interface Document {
  data: DocumentData
  filePath: string
}

export const getDocuments = (): Document[] => {
  const documents = documentFilePaths.map((filePath) => {
    const source = fs.readFileSync(path.join(DOCUMENTS_PATH, filePath), 'utf-8')
    const parsed = matter(source)
    const data = parsed.data as DocumentData

    return {
      data,
      filePath,
    }
  })

  documents.sort((a, b) => {
    const leftWeight = a.data.indexWeight ?? 0
    const rightWeight = b.data.indexWeight ?? 0

    if (leftWeight > rightWeight) {
      return 1
    }
    if (leftWeight < rightWeight) {
      return -1
    }
    const leftTitle = typeof a.data.title === 'string' ? a.data.title : ''
    const rightTitle = typeof b.data.title === 'string' ? b.data.title : ''
    return leftTitle.localeCompare(rightTitle)
  })

  return documents
}

export const getDocumentBySlug = async (slug: string) => {
  const documentFilePath = path.join(DOCUMENTS_PATH, `${slug}.mdx`)
  const source = fs.readFileSync(documentFilePath, 'utf-8')

  const parsed = matter(source)
  const data = parsed.data as DocumentData

  const result = await unified()
    .use(remarkParse)
    .use(remarkGfm)
    .use(remarkRehype, {allowDangerousHtml: true})
    .use(rehypeStringify, {allowDangerousHtml: true})
    .process(parsed.content)

  return { source: result.toString(), data }
}
