import { NextRequest, NextResponse } from 'next/server'

const CPP_SERVICE = process.env.CPP_SERVICE_URL || 'http://localhost:9000'

export const runtime = 'nodejs'
export const maxDuration = 60

export async function POST(request: NextRequest) {
  const operation = request.headers.get('x-operation') || 'compress'
  const filename   = request.headers.get('x-filename') || 'file'

  let bodyBuffer: ArrayBuffer
  try {
    bodyBuffer = await request.arrayBuffer()
  } catch {
    return NextResponse.json({ error: 'Failed to read request body' }, { status: 400 })
  }

  if (bodyBuffer.byteLength === 0) {
    return NextResponse.json({ error: 'Empty file' }, { status: 400 })
  }

  const endpoint = operation === 'decompress' ? '/decompress' : '/compress'

  let cppResponse: Response
  try {
    cppResponse = await fetch(`${CPP_SERVICE}${endpoint}`, {
      method: 'POST',
      body: bodyBuffer,
      headers: { 'Content-Type': 'application/octet-stream' },
      signal: AbortSignal.timeout(55_000),
    })
  } catch (err) {
    console.error('C++ service unreachable:', err)
    return NextResponse.json(
      { error: 'Compression service unavailable. Is the C++ server running?' },
      { status: 503 }
    )
  }

  if (!cppResponse.ok) {
    const errText = await cppResponse.text()
    return NextResponse.json({ error: errText }, { status: cppResponse.status })
  }

  const resultBuffer = await cppResponse.arrayBuffer()

  // Forward stats headers
  const responseHeaders: Record<string, string> = {
    'Content-Type': 'application/octet-stream',
    'Access-Control-Allow-Origin': '*',
  }
  const statKeys = ['X-Original-Size', 'X-Compressed-Size', 'X-Ratio', 'X-Time-Ms', 'X-Threads', 'X-Blocks', 'X-Time-Ms']
  for (const key of statKeys) {
    const val = cppResponse.headers.get(key)
    if (val) responseHeaders[key] = val
  }

  // Build download filename
  const ext = operation === 'compress' ? '.mtfc' : filename.replace(/\.mtfc$/, '') || 'decompressed'
  responseHeaders['Content-Disposition'] = `attachment; filename="${
    operation === 'compress' ? filename + '.mtfc' : filename.replace(/\.mtfc$/, '')
  }"`

  return new NextResponse(resultBuffer, { status: 200, headers: responseHeaders })
}

export async function GET() {
  try {
    const health = await fetch(`${CPP_SERVICE}/health`, { signal: AbortSignal.timeout(3000) })
    const data   = await health.json()
    // Normalize: C++ server returns {status:"ok"}, frontend expects "online"
    return NextResponse.json({ status: 'online', threads: data.threads ?? 0 })
  } catch {
    return NextResponse.json({ status: 'offline' }, { status: 503 })
  }
}
