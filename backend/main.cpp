// ============================================================
//  Multithreaded File Compression Service
//  HTTP Server (Winsock2 / POSIX sockets)
//  Block-parallel zstd compression
// ============================================================

#ifdef _WIN32
#  define _WIN32_WINNT 0x0601
#  include <winsock2.h>
#  include <ws2tcpip.h>
#  pragma comment(lib, "ws2_32.lib")
   typedef SOCKET sock_t;
#  define SOCK_INVALID INVALID_SOCKET
#  define sock_close closesocket
#  define sock_error WSAGetLastError()
#else
#  include <sys/socket.h>
#  include <netinet/in.h>
#  include <unistd.h>
#  include <arpa/inet.h>
   typedef int sock_t;
#  define SOCK_INVALID -1
#  define sock_close close
#  define sock_error errno
#endif

#include <iostream>
#include <sstream>
#include <fstream>
#include <filesystem>
#include <string>
#include <vector>
#include <map>
#include <thread>
#include <mutex>
#include <atomic>
#include <future>
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <chrono>
#include <iomanip>

#include "thread_pool.hpp"
#include "compressor.hpp"

// ---- Logging ------------------------------------------------
static std::mutex log_mutex;

static void log(const std::string& msg) {
    auto now = std::chrono::system_clock::now();
    auto t   = std::chrono::system_clock::to_time_t(now);
    struct tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif
    std::unique_lock<std::mutex> lk(log_mutex);
    std::cout << "[" << std::put_time(&tm_buf, "%H:%M:%S") << "] " << msg << "\n";
    std::cout.flush();
}

// ---- Thread-usage CSV logging -------------------------------
struct FileStats;  // forward declaration for write_thread_log

static std::filesystem::path g_log_dir;

static void write_thread_log(const std::string& upload_filename,
                              const std::string& operation,
                              size_t original_size,
                              size_t result_size,
                              double ratio,
                              double time_ms,
                              int threads_used,
                              int blocks)
{
    namespace fs = std::filesystem;

    // Strip any path from the filename and replace unsafe chars
    std::string safe = upload_filename;
    {
        auto slash = safe.find_last_of("/\\");
        if (slash != std::string::npos) safe = safe.substr(slash + 1);
    }
    for (char& c : safe)
        if (c == ':' || c == '*' || c == '?' || c == '"' ||
            c == '<' || c == '>' || c == '|') c = '_';
    if (safe.empty()) safe = "unknown";

    fs::path log_dir = g_log_dir;
    std::error_code ec;
    fs::create_directories(log_dir, ec);
    if (ec) { log("thread_logs dir error: " + ec.message()); return; }

    fs::path csv_path = log_dir / (safe + ".csv");
    bool write_header = !fs::exists(csv_path);

    std::ofstream f(csv_path, std::ios::app);
    if (!f) return;

    if (write_header)
        f << "timestamp,operation,threads_used,blocks,"
             "original_size_bytes,result_size_bytes,ratio_pct,time_ms\n";

    auto now = std::chrono::system_clock::now();
    auto t   = std::chrono::system_clock::to_time_t(now);
    struct tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif
    char ts[32];
    std::strftime(ts, sizeof(ts), "%Y-%m-%d %H:%M:%S", &tm_buf);

    f << ts            << ","
      << operation     << ","
      << threads_used  << ","
      << blocks        << ","
      << original_size << ","
      << result_size   << ","
      << std::fixed << std::setprecision(2) << ratio    << ","
      << std::fixed << std::setprecision(2) << time_ms  << "\n";
}

// ---- HTTP helpers -------------------------------------------
struct HttpRequest {
    std::string method, path, version;
    std::map<std::string, std::string> headers;
    std::vector<uint8_t> body;
};

struct HttpResponse {
    int code = 200;
    std::string status = "OK";
    std::map<std::string, std::string> headers;
    std::vector<uint8_t> body;

    void set_json(const std::string& json) {
        body.assign(json.begin(), json.end());
        headers["Content-Type"] = "application/json";
    }
    void set_binary(const std::vector<uint8_t>& data,
                    const std::string& ct = "application/octet-stream") {
        body = data;
        headers["Content-Type"] = ct;
    }
};

// Maximum sizes to prevent resource exhaustion
static constexpr size_t MAX_LINE_LEN  = 8192;
static constexpr size_t MAX_BODY_SIZE = 512ULL * 1024 * 1024; // 512 MB

static std::string recv_line(sock_t s) {
    std::string line;
    line.reserve(256);
    char c = '\0';
    while (line.size() < MAX_LINE_LEN) {
        int r = recv(s, &c, 1, 0);
        if (r <= 0) break;
        if (c == '\n') break;
        if (c != '\r') line += c;
    }
    return line;
}

static bool recv_exact(sock_t s, std::vector<uint8_t>& buf, size_t n) {
    buf.resize(n);
    size_t received = 0;
    while (received < n) {
        int r = recv(s, reinterpret_cast<char*>(buf.data() + received),
                     static_cast<int>(n - received), 0);
        if (r <= 0) return false;
        received += static_cast<size_t>(r);
    }
    return true;
}

static bool parse_request(sock_t s, HttpRequest& req) {
    std::string line = recv_line(s);
    if (line.empty()) return false;
    std::istringstream ss(line);
    ss >> req.method >> req.path >> req.version;

    size_t content_length = 0;
    while (true) {
        line = recv_line(s);
        if (line.empty()) break;
        auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string key = line.substr(0, colon);
        std::string val = line.substr(colon + 1);
        while (!val.empty() && (val[0] == ' ' || val[0] == '\t')) val.erase(0, 1);
        while (!val.empty() && (val.back() == ' ' || val.back() == '\t')) val.pop_back();
        std::transform(key.begin(), key.end(), key.begin(), ::tolower);
        req.headers[key] = val;
        if (key == "content-length") {
            size_t cl = std::stoul(val);
            if (cl > MAX_BODY_SIZE) return false;
            content_length = cl;
        }
    }

    if (content_length > 0) {
        if (!recv_exact(s, req.body, content_length)) return false;
    }
    return true;
}

static void send_response(sock_t s, const HttpResponse& res) {
    std::ostringstream hdr;
    hdr << "HTTP/1.1 " << res.code << " " << res.status << "\r\n";
    hdr << "Content-Length: " << res.body.size() << "\r\n";
    hdr << "Access-Control-Allow-Origin: *\r\n";
    hdr << "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n";
    hdr << "Access-Control-Allow-Headers: Content-Type, X-Filename, X-Operation\r\n";
    for (const auto& [k, v] : res.headers) hdr << k << ": " << v << "\r\n";
    hdr << "\r\n";
    std::string hdr_str = hdr.str();
    (void)send(s, hdr_str.c_str(), static_cast<int>(hdr_str.size()), 0);
    if (!res.body.empty()) {
        (void)send(s, reinterpret_cast<const char*>(res.body.data()),
                   static_cast<int>(res.body.size()), 0);
    }
}

// Escape a string for safe embedding in a JSON value
static std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:   out += c;      break;
        }
    }
    return out;
}

// ---- Parallel compression -----------------------------------
// 4 MB blocks — large enough for zstd's long-distance matching,
// small enough to keep parallelism on multi-MB files.
static constexpr size_t BLOCK_SIZE     = 4ULL * 1024 * 1024;
static constexpr size_t MAX_BLOCKS     = 65536; // sanity cap

struct FileStats {
    size_t original_size   = 0;
    size_t compressed_size = 0;
    double ratio           = 0.0;
    double time_ms         = 0.0;
    int    threads_used    = 0;
    int    blocks          = 0;
};

static std::vector<uint8_t> compress_file_parallel(
    const uint8_t* src, size_t src_len,
    ThreadPool& pool,
    FileStats& stats)
{
    auto t0 = std::chrono::high_resolution_clock::now();

    size_t num_blocks = (src_len + BLOCK_SIZE - 1) / BLOCK_SIZE;
    if (num_blocks == 0) num_blocks = 1;

    log("Compressing " + std::to_string(src_len) + " bytes in " +
        std::to_string(num_blocks) + " blocks using " +
        std::to_string(pool.thread_count()) + " threads");

    std::vector<std::future<mtfc::CompressedBlock>> futures;
    futures.reserve(num_blocks);

    for (size_t i = 0; i < num_blocks; ++i) {
        size_t offset       = i * BLOCK_SIZE;
        size_t blen         = std::min(BLOCK_SIZE, src_len - offset);
        const uint8_t* bptr = src + offset;
        futures.emplace_back(pool.enqueue([bptr, blen]() {
            return mtfc::compress_block(bptr, blen);
        }));
    }

    // Output format:
    //  magic(8) + num_blocks(8) + original_total_size(8)
    //  + for each block: [block_size(8)] [block_data]
    std::vector<uint8_t> out;
    const uint8_t file_hdr[] = {'M','T','F','C', 0x01, 0x00, 0x00, 0x00};
    out.insert(out.end(), file_hdr, file_hdr + 8);
    for (int k = 0; k < 8; ++k) out.push_back(static_cast<uint8_t>((num_blocks >> (k*8)) & 0xFF));
    for (int k = 0; k < 8; ++k) out.push_back(static_cast<uint8_t>((src_len   >> (k*8)) & 0xFF));

    for (size_t i = 0; i < num_blocks; ++i) {
        auto blk    = futures[i].get();
        size_t bs   = blk.data.size();
        for (int k = 0; k < 8; ++k) out.push_back(static_cast<uint8_t>((bs >> (k*8)) & 0xFF));
        out.insert(out.end(), blk.data.begin(), blk.data.end());
        log("  Block " + std::to_string(i) + ": " + std::to_string(bs) + " bytes");
    }

    auto t1      = std::chrono::high_resolution_clock::now();
    double elapsed = std::chrono::duration<double, std::milli>(t1 - t0).count();

    stats.original_size   = src_len;
    stats.compressed_size = out.size();
    stats.ratio           = (src_len > 0)
                            ? std::max(0.0, (1.0 - static_cast<double>(out.size()) / static_cast<double>(src_len)) * 100.0)
                            : 0.0;
    stats.time_ms         = elapsed;
    stats.threads_used    = static_cast<int>(pool.thread_count());
    stats.blocks          = static_cast<int>(num_blocks);

    log("Compression done in " + std::to_string(static_cast<int>(elapsed)) +
        "ms, ratio=" + std::to_string(static_cast<int>(stats.ratio)) + "%");
    return out;
}

static std::vector<uint8_t> decompress_file_parallel(
    const uint8_t* src, size_t src_len,
    ThreadPool& pool,
    FileStats& stats)
{
    auto t0 = std::chrono::high_resolution_clock::now();

    if (src_len < 24) throw std::runtime_error("File too small to be MTFC");

    if (src[0]!='M' || src[1]!='T' || src[2]!='F' || src[3]!='C')
        throw std::runtime_error("Invalid MTFC magic");

    size_t pos = 8; // skip magic

    size_t num_blocks = 0;
    for (int k = 0; k < 8; ++k) num_blocks |= static_cast<size_t>(src[pos+k]) << (k*8);
    pos += 8;

    if (num_blocks == 0 || num_blocks > MAX_BLOCKS)
        throw std::runtime_error("Invalid block count: " + std::to_string(num_blocks));

    size_t orig_total = 0;
    for (int k = 0; k < 8; ++k) orig_total |= static_cast<size_t>(src[pos+k]) << (k*8);
    pos += 8;

    if (orig_total > MAX_BODY_SIZE)
        throw std::runtime_error("Decompressed size exceeds limit");

    log("Decompressing " + std::to_string(num_blocks) + " blocks, orig=" +
        std::to_string(orig_total) + " bytes");

    struct BlockInfo { size_t offset; size_t size; };
    std::vector<BlockInfo> block_infos(num_blocks);
    for (size_t i = 0; i < num_blocks; ++i) {
        if (pos + 8 > src_len) throw std::runtime_error("Truncated block header");
        size_t bs = 0;
        for (int k = 0; k < 8; ++k) bs |= static_cast<size_t>(src[pos+k]) << (k*8);
        pos += 8;
        if (pos + bs > src_len) throw std::runtime_error("Truncated block data");
        block_infos[i] = {pos, bs};
        pos += bs;
    }

    std::vector<std::future<std::vector<uint8_t>>> futures;
    futures.reserve(num_blocks);
    for (size_t i = 0; i < num_blocks; ++i) {
        const uint8_t* bptr = src + block_infos[i].offset;
        size_t blen         = block_infos[i].size;
        futures.emplace_back(pool.enqueue([bptr, blen]() {
            return mtfc::decompress_block(bptr, blen);
        }));
    }

    std::vector<uint8_t> out;
    out.reserve(orig_total);
    for (auto& f : futures) {
        auto blk = f.get();
        out.insert(out.end(), blk.begin(), blk.end());
    }

    auto t1 = std::chrono::high_resolution_clock::now();
    stats.time_ms         = std::chrono::duration<double, std::milli>(t1 - t0).count();
    stats.original_size   = src_len;
    stats.compressed_size = out.size();
    stats.threads_used    = static_cast<int>(pool.thread_count());
    stats.blocks          = static_cast<int>(num_blocks);
    return out;
}

// ---- Request handler ----------------------------------------
static void handle_client(sock_t client, ThreadPool& pool) {
    HttpRequest req;
    if (!parse_request(client, req)) { sock_close(client); return; }

    HttpResponse res;

    if (req.method == "OPTIONS") {
        res.code = 204; res.status = "No Content";
        send_response(client, res);
        sock_close(client);
        return;
    }

    if (req.path == "/health" && req.method == "GET") {
        res.set_json("{\"status\":\"ok\",\"threads\":" +
            std::to_string(pool.thread_count()) + "}");
    }
    else if (req.path == "/compress" && req.method == "POST") {
        if (req.body.empty()) {
            res.code = 400; res.status = "Bad Request";
            res.set_json("{\"error\":\"No body provided\"}");
        } else {
            try {
                FileStats stats{};
                auto compressed = compress_file_parallel(
                    req.body.data(), req.body.size(), pool, stats);
                res.set_binary(compressed);
                res.headers["X-Original-Size"]   = std::to_string(stats.original_size);
                res.headers["X-Compressed-Size"] = std::to_string(stats.compressed_size);
                res.headers["X-Ratio"]           = std::to_string(static_cast<int>(stats.ratio));
                res.headers["X-Time-Ms"]         = std::to_string(static_cast<int>(stats.time_ms));
                res.headers["X-Threads"]         = std::to_string(stats.threads_used);
                res.headers["X-Blocks"]          = std::to_string(stats.blocks);
                res.headers["Access-Control-Expose-Headers"] =
                    "X-Original-Size,X-Compressed-Size,X-Ratio,X-Time-Ms,X-Threads,X-Blocks";
                std::string fname = req.headers.count("x-filename") ? req.headers.at("x-filename") : "unknown";
                write_thread_log(fname, "compress", stats.original_size, stats.compressed_size,
                                 stats.ratio, stats.time_ms, stats.threads_used, stats.blocks);
            } catch (const std::exception& e) {
                res.code = 500; res.status = "Internal Server Error";
                res.set_json("{\"error\":\"" + json_escape(e.what()) + "\"}");
            }
        }
    }
    else if (req.path == "/decompress" && req.method == "POST") {
        if (req.body.empty()) {
            res.code = 400; res.status = "Bad Request";
            res.set_json("{\"error\":\"No body provided\"}");
        } else {
            try {
                FileStats stats{};
                auto decompressed = decompress_file_parallel(
                    req.body.data(), req.body.size(), pool, stats);
                res.set_binary(decompressed);
                res.headers["X-Time-Ms"] = std::to_string(static_cast<int>(stats.time_ms));
                res.headers["X-Threads"] = std::to_string(stats.threads_used);
                res.headers["Access-Control-Expose-Headers"] = "X-Time-Ms,X-Threads";
                std::string fname = req.headers.count("x-filename") ? req.headers.at("x-filename") : "unknown";
                write_thread_log(fname, "decompress", stats.original_size, stats.compressed_size,
                                 0.0, stats.time_ms, stats.threads_used, stats.blocks);
            } catch (const std::exception& e) {
                res.code = 500; res.status = "Internal Server Error";
                res.set_json("{\"error\":\"" + json_escape(e.what()) + "\"}");
            }
        }
    }
    else {
        res.code = 404; res.status = "Not Found";
        res.set_json("{\"error\":\"Not found\"}");
    }

    send_response(client, res);
    sock_close(client);
}

// ---- Main ---------------------------------------------------
int main(int argc, char* argv[]) {
    // Set log dir to <project_root>/thread_logs, anchored to exe location
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        fs::path exe_dir = fs::canonical(fs::path(argv[0]), ec).parent_path();
        if (ec) exe_dir = fs::path(argv[0]).parent_path();
        g_log_dir = exe_dir.parent_path() / "thread_logs";
    }

    uint16_t port   = 9000;
    int      threads = static_cast<int>(std::thread::hardware_concurrency());
    if (threads < 2) threads = 2;

    for (int i = 1; i < argc; ++i) {
        std::string arg(argv[i]);
        if (arg.rfind("--port=", 0) == 0)
            port = static_cast<uint16_t>(std::stoi(arg.substr(7)));
        if (arg.rfind("--threads=", 0) == 0)
            threads = std::stoi(arg.substr(10));
    }

#ifdef _WIN32
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::cerr << "WSAStartup failed\n"; return 1;
    }
#endif

    ThreadPool pool(static_cast<size_t>(threads));
    log("Thread pool: " + std::to_string(threads) + " workers");
    log("Thread logs: " + g_log_dir.string());

    sock_t server = socket(AF_INET, SOCK_STREAM, 0);
    if (server == SOCK_INVALID) { std::cerr << "socket() failed\n"; return 1; }

    int opt = 1;
    if (setsockopt(server, SOL_SOCKET, SO_REUSEADDR,
                   reinterpret_cast<const char*>(&opt), sizeof(opt)) < 0) {
        std::cerr << "setsockopt() failed\n";
    }

    sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port        = htons(port);

    if (bind(server, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        std::cerr << "bind() failed on port " << port << "\n"; return 1;
    }
    if (listen(server, 64) < 0) { std::cerr << "listen() failed\n"; return 1; }

    log("MTFC Server listening on port " + std::to_string(port));
    log("Endpoints: POST /compress, POST /decompress, GET /health");

    while (true) {
        sockaddr_in client_addr{};
        socklen_t   client_len = sizeof(client_addr);
        sock_t client = accept(server, reinterpret_cast<sockaddr*>(&client_addr), &client_len);
        if (client == SOCK_INVALID) continue;

        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &client_addr.sin_addr, ip, sizeof(ip));
        log("Connection from " + std::string(ip));

        std::thread([client, &pool]() {
            handle_client(client, pool);
        }).detach();
    }

#ifdef _WIN32
    WSACleanup();
#endif
    return 0;
}
