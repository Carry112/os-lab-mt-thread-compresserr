'use client'

import { useState, useCallback, useRef, useEffect } from 'react'
import styles from './page.module.css'

// ── Types ────────────────────────────────────────────────────
interface CompressionStats {
  originalSize: number
  compressedSize: number
  ratio: number
  timeMs: number
  threads: number
  blocks: number
  filename: string
  operation: 'compress' | 'decompress'
}

interface ServiceStatus {
  status: 'checking' | 'online' | 'offline'
  threads?: number
}

type Phase = 'idle' | 'uploading' | 'processing' | 'done' | 'error'

// ── Helpers ──────────────────────────────────────────────────
function formatBytes(bytes: number): string {
  if (bytes === 0) return '0 B'
  const k = 1024
  const sizes = ['B', 'KB', 'MB', 'GB']
  const i = Math.floor(Math.log(bytes) / Math.log(k))
  return `${(bytes / Math.pow(k, i)).toFixed(2)} ${sizes[i]}`
}

function formatTime(ms: number): string {
  if (ms < 1000) return `${ms}ms`
  return `${(ms / 1000).toFixed(2)}s`
}

// ── Thread Visualizer ────────────────────────────────────────
function ThreadVisualizer({ count, active }: { count: number; active: boolean }) {
  return (
    <div className={styles.threads}>
      {Array.from({ length: Math.min(count, 16) }).map((_, i) => (
        <div
          key={i}
          className={`${styles.threadBar} ${active ? styles.threadActive : ''}`}
          style={{ animationDelay: `${i * 0.07}s` }}
          aria-label={`Thread ${i + 1}`}
        />
      ))}
    </div>
  )
}

// ── Stat Card ────────────────────────────────────────────────
function StatCard({
  label, value, unit, glow, icon,
}: { label: string; value: string | number; unit?: string; glow?: string; icon: string }) {
  return (
    <div className={`${styles.statCard} ${glow ? styles[glow] : ''}`}>
      <div className={styles.statIcon}>{icon}</div>
      <div className={styles.statValue}>
        {value}
        {unit && <span className={styles.statUnit}>{unit}</span>}
      </div>
      <div className={styles.statLabel}>{label}</div>
    </div>
  )
}

// ── Main Page ────────────────────────────────────────────────
export default function HomePage() {
  const [phase, setPhase]           = useState<Phase>('idle')
  const [operation, setOperation]   = useState<'compress' | 'decompress'>('compress')
  const [dragOver, setDragOver]     = useState(false)
  const [stats, setStats]           = useState<CompressionStats | null>(null)
  const [error, setError]           = useState<string | null>(null)
  const [progress, setProgress]     = useState(0)
  const [serviceStatus, setService] = useState<ServiceStatus>({ status: 'checking' })
  const [history, setHistory]       = useState<CompressionStats[]>([])
  const [selectedFile, setSelectedFile] = useState<File | null>(null)
  const fileInputRef = useRef<HTMLInputElement>(null)
  const progressRef  = useRef<ReturnType<typeof setInterval> | null>(null)

  // ── Check service health ──────────────────────────────────
  useEffect(() => {
    const check = async () => {
      try {
        const res = await fetch('/api/compress')
        const data = await res.json()
        setService({ status: data.status === 'online' ? 'online' : 'offline', threads: data.threads })
      } catch {
        setService({ status: 'offline' })
      }
    }
    check()
    const interval = setInterval(check, 8000)
    return () => clearInterval(interval)
  }, [])

  // ── Fake progress animation ───────────────────────────────
  const startProgress = () => {
    setProgress(0)
    let p = 0
    progressRef.current = setInterval(() => {
      p += Math.random() * 4
      if (p >= 90) { clearInterval(progressRef.current!); p = 90 }
      setProgress(Math.min(p, 90))
    }, 100)
  }
  const finishProgress = () => {
    if (progressRef.current) clearInterval(progressRef.current)
    setProgress(100)
  }

  // ── Process file ──────────────────────────────────────────
  const processFile = useCallback(async (file: File) => {
    if (!file) return

    setError(null)
    setStats(null)
    setSelectedFile(file)
    setPhase('uploading')
    startProgress()

    await new Promise(r => setTimeout(r, 300))
    setPhase('processing')

    try {
      const arrayBuffer = await file.arrayBuffer()

      const res = await fetch('/api/compress', {
        method: 'POST',
        body: arrayBuffer,
        headers: {
          'Content-Type': 'application/octet-stream',
          'X-Operation': operation,
          'X-Filename': file.name,
        },
      })

      finishProgress()

      if (!res.ok) {
        const err = await res.json().catch(() => ({ error: res.statusText }))
        throw new Error(err.error || 'Compression failed')
      }

      // Parse stats from headers
      const s: CompressionStats = {
        originalSize:   parseInt(res.headers.get('x-original-size')   || String(file.size)),
        compressedSize: parseInt(res.headers.get('x-compressed-size') || '0'),
        ratio:          parseInt(res.headers.get('x-ratio')           || '0'),
        timeMs:         parseInt(res.headers.get('x-time-ms')         || '0'),
        threads:        parseInt(res.headers.get('x-threads')         || '1'),
        blocks:         parseInt(res.headers.get('x-blocks')          || '1'),
        filename: file.name,
        operation,
      }
      setStats(s)
      setHistory(h => [s, ...h].slice(0, 8))
      setPhase('done')

      // Trigger download
      const blob = await res.blob()
      const url  = URL.createObjectURL(blob)
      const a    = document.createElement('a')
      a.href     = url
      a.download = operation === 'compress' ? `${file.name}.mtfc` : file.name.replace(/\.mtfc$/, '')
      document.body.appendChild(a)
      a.click()
      document.body.removeChild(a)
      URL.revokeObjectURL(url)

    } catch (err: unknown) {
      finishProgress()
      setError(err instanceof Error ? err.message : 'Unknown error')
      setPhase('error')
    }
  }, [operation])

  // ── Drag & Drop ───────────────────────────────────────────
  const onDrop = useCallback((e: React.DragEvent) => {
    e.preventDefault()
    setDragOver(false)
    const file = e.dataTransfer.files[0]
    if (file) processFile(file)
  }, [processFile])

  const onFileChange = (e: React.ChangeEvent<HTMLInputElement>) => {
    const file = e.target.files?.[0]
    if (file) processFile(file)
    e.target.value = ''
  }

  const reset = () => {
    setPhase('idle')
    setStats(null)
    setError(null)
    setProgress(0)
    setSelectedFile(null)
  }

  // ── Render ────────────────────────────────────────────────
  return (
    <main className={styles.main}>
      {/* Background orbs */}
      <div className={styles.orb1} />
      <div className={styles.orb2} />

      {/* Header */}
      <header className={styles.header}>
        <div className={styles.logo}>
          <span className={styles.logoIcon}>⚡</span>
          <span className={styles.logoText}>MTFC</span>
          <span className={styles.logoBadge}>v1.0</span>
        </div>
        <div className={styles.headerRight}>
          <div className={`${styles.statusPill} ${styles[serviceStatus.status]}`}>
            <span className={styles.statusDot} />
            {serviceStatus.status === 'checking' ? 'Checking...' :
             serviceStatus.status === 'online'
               ? `Engine Online · ${serviceStatus.threads} Threads`
               : 'Engine Offline'}
          </div>
        </div>
      </header>

      {/* Hero */}
      <section className={styles.hero}>
        <h1 className={styles.heroTitle}>
          Multithreaded
          <span className={styles.heroGrad}> File Compression</span>
        </h1>
        <p className={styles.heroSub}>
          Powered by a custom C++ LZ77 + Huffman engine running in parallel across all CPU threads.
          Block-level parallelism for maximum throughput.
        </p>
      </section>

      {/* Operation Toggle */}
      <div className={styles.toggle}>
        <button
          id="btn-compress"
          className={`${styles.toggleBtn} ${operation === 'compress' ? styles.toggleActive : ''}`}
          onClick={() => { setOperation('compress'); reset() }}
          aria-pressed={operation === 'compress'}
        >
          🗜️ Compress
        </button>
        <button
          id="btn-decompress"
          className={`${styles.toggleBtn} ${operation === 'decompress' ? styles.toggleActive : ''}`}
          onClick={() => { setOperation('decompress'); reset() }}
          aria-pressed={operation === 'decompress'}
        >
          📂 Decompress
        </button>
      </div>

      {/* Drop Zone */}
      <section
        className={`${styles.dropZone} ${dragOver ? styles.dragOver : ''} ${phase === 'processing' ? styles.processing : ''}`}
        onDragOver={e => { e.preventDefault(); setDragOver(true) }}
        onDragLeave={() => setDragOver(false)}
        onDrop={onDrop}
        onClick={() => phase === 'idle' || phase === 'error' || phase === 'done' ? fileInputRef.current?.click() : undefined}
        role="button"
        tabIndex={0}
        aria-label="File drop zone"
        id="drop-zone"
        onKeyDown={e => e.key === 'Enter' && fileInputRef.current?.click()}
      >
        <input
          ref={fileInputRef}
          type="file"
          className={styles.hiddenInput}
          onChange={onFileChange}
          accept={operation === 'decompress' ? '.mtfc' : '*'}
          id="file-input"
        />

        {/* Animated border rings */}
        <div className={styles.ring1} />
        <div className={styles.ring2} />

        {phase === 'idle' && (
          <div className={styles.dropContent}>
            <div className={styles.dropIcon}>
              {operation === 'compress' ? '🗜️' : '📂'}
            </div>
            <p className={styles.dropTitle}>
              Drop {operation === 'decompress' ? '.mtfc file' : 'any file'} here
            </p>
            <p className={styles.dropSub}>or click to browse</p>
            <div className={styles.dropHint}>
              {operation === 'compress'
                ? 'Supports any file type · Block-parallel LZ77+Huffman'
                : 'Only .mtfc files generated by MTFC'}
            </div>
          </div>
        )}

        {(phase === 'uploading' || phase === 'processing') && (
          <div className={styles.dropContent}>
            <div className={styles.progressRing}>
              <svg viewBox="0 0 80 80" className={styles.progressSvg}>
                <circle cx="40" cy="40" r="34" fill="none" stroke="rgba(99,102,241,0.15)" strokeWidth="6"/>
                <circle
                  cx="40" cy="40" r="34" fill="none"
                  stroke="url(#pg)" strokeWidth="6"
                  strokeLinecap="round"
                  strokeDasharray={`${2 * Math.PI * 34}`}
                  strokeDashoffset={`${2 * Math.PI * 34 * (1 - progress / 100)}`}
                  style={{ transition: 'stroke-dashoffset 0.2s ease', transform: 'rotate(-90deg)', transformOrigin: 'center' }}
                />
                <defs>
                  <linearGradient id="pg" x1="0%" y1="0%" x2="100%" y2="100%">
                    <stop offset="0%" stopColor="#6366f1"/>
                    <stop offset="100%" stopColor="#06b6d4"/>
                  </linearGradient>
                </defs>
              </svg>
              <span className={styles.progressPct}>{Math.round(progress)}%</span>
            </div>
            <p className={styles.dropTitle}>
              {phase === 'uploading' ? 'Reading file...' : `${operation === 'compress' ? 'Compressing' : 'Decompressing'}...`}
            </p>
            {selectedFile && <p className={styles.dropSub}>{selectedFile.name}</p>}
            <ThreadVisualizer count={serviceStatus.threads || 4} active={phase === 'processing'} />
          </div>
        )}

        {phase === 'done' && stats && (
          <div className={styles.dropContent}>
            <div className={styles.doneCheck}>✓</div>
            <p className={styles.dropTitle}>
              {operation === 'compress' ? 'Compression' : 'Decompression'} Complete!
            </p>
            <p className={styles.dropSub}>Download started automatically</p>
            <button id="btn-again" className={styles.againBtn} onClick={e => { e.stopPropagation(); reset() }}>
              Process Another File
            </button>
          </div>
        )}

        {phase === 'error' && (
          <div className={styles.dropContent}>
            <div className={styles.errorIcon}>✕</div>
            <p className={styles.dropTitle}>Error</p>
            <p className={styles.errorMsg}>{error}</p>
            <button id="btn-retry" className={styles.againBtn} onClick={e => { e.stopPropagation(); reset() }}>
              Try Again
            </button>
          </div>
        )}
      </section>

      {/* Stats Panel */}
      {stats && (
        <section className={styles.statsPanel} aria-label="Compression statistics">
          <h2 className={styles.statsTitle}>📊 Compression Results</h2>
          <div className={styles.statsGrid}>
            <StatCard
              icon="📦"
              label="Original Size"
              value={formatBytes(stats.originalSize)}
              glow="glowBlue"
            />
            <StatCard
              icon="🗜️"
              label="Compressed Size"
              value={formatBytes(stats.compressedSize)}
              glow="glowCyan"
            />
            <StatCard
              icon="📉"
              label="Compression Ratio"
              value={`${stats.ratio}%`}
              glow={stats.ratio > 50 ? 'glowGreen' : stats.ratio > 20 ? 'glowBlue' : 'glowOrange'}
            />
            <StatCard
              icon="⚡"
              label="Processing Time"
              value={formatTime(stats.timeMs)}
              glow="glowPurple"
            />
            <StatCard
              icon="🧵"
              label="Threads Used"
              value={stats.threads}
              glow="glowCyan"
            />
            <StatCard
              icon="🧱"
              label="Parallel Blocks"
              value={stats.blocks}
              glow="glowBlue"
            />
          </div>

          {/* Throughput bar */}
          <div className={styles.throughputBar}>
            <span className={styles.throughputLabel}>Throughput</span>
            <span className={styles.throughputValue}>
              {stats.timeMs > 0
                ? formatBytes(Math.round(stats.originalSize / (stats.timeMs / 1000))) + '/s'
                : '—'}
            </span>
          </div>

          {/* Ratio visualization */}
          <div className={styles.ratioViz} aria-label={`Compression ratio visualization: ${stats.ratio}% saved`}>
            <div className={styles.ratioLabel}>
              <span>0</span>
              <span>Space Saved: {stats.ratio}%</span>
              <span>100%</span>
            </div>
            <div className={styles.ratioTrack}>
              <div className={styles.ratioFill} style={{ width: `${Math.max(0, Math.min(100, stats.ratio))}%` }} />
            </div>
          </div>
        </section>
      )}

      {/* Architecture panel */}
      <section className={styles.archPanel}>
        <h2 className={styles.archTitle}>⚙️ How It Works</h2>
        <div className={styles.archGrid}>
          <div className={styles.archCard}>
            <div className={styles.archNum}>01</div>
            <h3>Block Splitting</h3>
            <p>File is divided into 2 MB blocks for independent processing</p>
          </div>
          <div className={styles.archConnector}>→</div>
          <div className={styles.archCard}>
            <div className={styles.archNum}>02</div>
            <h3>Thread Pool</h3>
            <p>Each block assigned to a worker thread via lock-free job queue</p>
          </div>
          <div className={styles.archConnector}>→</div>
          <div className={styles.archCard}>
            <div className={styles.archNum}>03</div>
            <h3>LZ77 + Huffman</h3>
            <p>Hash-chain LZ77 sliding window then Huffman entropy coding</p>
          </div>
          <div className={styles.archConnector}>→</div>
          <div className={styles.archCard}>
            <div className={styles.archNum}>04</div>
            <h3>Reassembly</h3>
            <p>Compressed blocks reassembled in order into final .mtfc file</p>
          </div>
        </div>
      </section>

      {/* History */}
      {history.length > 0 && (
        <section className={styles.historyPanel}>
          <h2 className={styles.statsTitle}>📋 Session History</h2>
          <div className={styles.historyList}>
            {history.map((h, i) => (
              <div key={i} className={styles.historyItem}>
                <span className={styles.historyOp}>
                  {h.operation === 'compress' ? '🗜️' : '📂'}
                </span>
                <span className={styles.historyName}>{h.filename}</span>
                <span className={styles.historySize}>{formatBytes(h.originalSize)}</span>
                <span className={styles.historyArrow}>→</span>
                <span className={styles.historySize}>{formatBytes(h.compressedSize)}</span>
                <span className={`${styles.historyRatio} ${h.ratio > 30 ? styles.ratioGood : ''}`}>
                  -{h.ratio}%
                </span>
                <span className={styles.historyTime}>{formatTime(h.timeMs)}</span>
              </div>
            ))}
          </div>
        </section>
      )}

      {/* Footer */}
      <footer className={styles.footer}>
        <p>MTFC · Custom LZ77 + Huffman · C++17 Thread Pool · Next.js 15 · Built for performance</p>
      </footer>
    </main>
  )
}
