# MTFC — Multithreaded File Compressor

An OS lab project that compresses and decompresses files using a multithreaded C++ backend and a Next.js frontend.

## Project Structure

```
├── backend/        C++ compression engine (zstd, thread pool)
├── frontend/       Next.js web interface
└── start.bat       Starts both services
```

## Prerequisites

- [MinGW / Strawberry Perl](https://strawberryperl.com/) (for C++ build)
- [CMake](https://cmake.org/)
- [Node.js](https://nodejs.org/) (v18+)

## Getting Started

```bat
start.bat
```

This compiles the C++ server (if not already built) and starts both services:

| Service   | URL                          |
|-----------|------------------------------|
| Frontend  | http://localhost:3000        |
| C++ Engine | http://localhost:9000/health |

## Manual Setup

### Backend

```bat
cd backend
build.bat
mtfc_server.exe --port=9000 --threads=4
```

### Frontend

```bat
cd frontend
npm install
npm run dev
```
