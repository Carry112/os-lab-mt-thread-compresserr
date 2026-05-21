import type { Metadata } from 'next'
import './globals.css'

export const metadata: Metadata = {
  title: 'MTFC — Multithreaded File Compressor',
  description: 'High-performance, parallel file compression powered by C++ LZ77+Huffman engine running on multiple CPU threads.',
  keywords: 'file compression, multithreaded, LZ77, Huffman, parallel compression',
  openGraph: {
    title: 'MTFC — Multithreaded File Compressor',
    description: 'Compress files at blazing speed using C++ parallel compression',
    type: 'website',
  },
}

export default function RootLayout({ children }: { children: React.ReactNode }) {
  return (
    <html lang="en">
      <body suppressHydrationWarning>{children}</body>
    </html>
  )
}
