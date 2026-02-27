#include <boost/asio.hpp>
#include <iostream>
#include <vector>
#include <string>
#include <memory>
#include <mutex>
#include <thread>
#include <chrono>
#include <atomic>
#include <algorithm>

using boost::asio::ip::tcp;
namespace asio = boost::asio;

struct ScanConfig {
    std::string target;
    int concurrency = 20;
    int timeout_ms  = 1200;
    std::vector<int> ports;
};

struct PortResult {
    int port;
    std::string status;
    std::string details;
};

ScanConfig parse_args(int argc, char* argv[]) {
    ScanConfig cfg;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--target" && i + 1 < argc) {
            cfg.target = argv[++i];
        }
        else if (arg == "--ports" && i + 1 < argc) {
            std::string range = argv[++i];
            size_t dash = range.find('-');
            if (dash != std::string::npos) {
                try {
                    int start = std::stoi(range.substr(0, dash));
                    int end   = std::stoi(range.substr(dash + 1));
                    for (int p = start; p <= end; ++p) {
                        if (p >= 1 && p <= 65535) cfg.ports.push_back(p);
                    }
                } catch (...) {
                    std::cerr << "Invalid port range format\n";
                }
            }
        }
    }
    return cfg;
}

class PortScanner {
public:
    PortScanner(asio::io_context& io, ScanConfig cfg)
        : io_(io), cfg_(std::move(cfg)), active_count(0), done_count(0),
          start_time(std::chrono::steady_clock::now()) {}

    void start() {
        total_ports = cfg_.ports.size();
        std::cerr << "Scanning " << total_ports << " ports on " << cfg_.target
                  << " (concurrency: " << cfg_.concurrency << ")...\n";

        for (int i = 0; i < cfg_.concurrency; ++i) {
            start_next();
        }
    }

    void print_summary() {
        auto now = std::chrono::steady_clock::now();
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - start_time).count();

        std::vector<int> open_ports;
        int closed = 0, filtered = 0, errors = 0;

        {
            std::lock_guard<std::mutex> lock(results_mutex);
            for (const auto& r : results) {
                if (r.status == "OPEN")     open_ports.push_back(r.port);
                else if (r.status == "CLOSED")   ++closed;
                else if (r.status == "FILTERED") ++filtered;
                else                              ++errors;
            }
        }

        std::sort(open_ports.begin(), open_ports.end());

        std::cout << "\n------------------------------------------------------------\n";
        std::cout << "                    Scan Results\n";
        std::cout << "------------------------------------------------------------\n";
        std::cout << " Host          : " << cfg_.target << "\n";
        std::cout << " Range         : " << cfg_.ports.front() << " - " << cfg_.ports.back() << "\n";
        std::cout << " Duration      : " << ms / 1000.0 << " sec (" << ms << " ms)\n";
        std::cout << "------------------------------------------------------------\n";

        if (!open_ports.empty()) {
            std::cout << " Open Ports (" << open_ports.size() << "):\n";
            for (int p : open_ports) {
                std::cout << "   - " << p << "\n";
            }
        } else {
            std::cout << " No open ports found\n";
        }

        std::cout << "------------------------------------------------------------\n";
        std::cout << " Statistics:\n";
        std::cout << "   Open       : " << open_ports.size() << "\n";
        std::cout << "   Closed     : " << closed << "\n";
        std::cout << "   Filtered   : " << filtered << "\n";
        std::cout << "   Errors     : " << errors << "\n";
        std::cout << "   Processed  : " << done_count.load() << " / " << total_ports << "\n";
        std::cout << "------------------------------------------------------------\n";
    }

private:
    void start_next() {
        int port = -1;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (cfg_.ports.empty()) {
                if (active_count == 0) io_.stop();
                return;
            }
            port = cfg_.ports.back();
            cfg_.ports.pop_back();
        }

        ++active_count;

        auto socket = std::make_shared<tcp::socket>(io_);
        auto timer  = std::make_shared<asio::steady_timer>(io_);

        tcp::resolver resolver(io_);
        std::string port_str = std::to_string(port);

        tcp::resolver::results_type endpoints;
        try {
            endpoints = resolver.resolve(cfg_.target, port_str);
        }
        catch (const boost::system::system_error& e) {
            add_result(port, "ERROR", e.code().message());
            finish_one();
            start_next();
            return;
        }

        timer->expires_after(std::chrono::milliseconds(cfg_.timeout_ms));
        timer->async_wait([this, socket, port, timer](const boost::system::error_code& ec) {
            if (ec == boost::asio::error::operation_aborted) return;
            if (!ec) {
                socket->close();
                add_result(port, "FILTERED", "timeout");
                finish_one();
                start_next();
            }
        });

        asio::async_connect(*socket, endpoints,
            [this, socket, timer, port](const boost::system::error_code& ec, const tcp::endpoint&) mutable {
                timer->cancel();

                if (ec == boost::asio::error::operation_aborted) {
                    finish_one();
                    start_next();
                    return;
                }

                if (!ec) {
                    std::cerr << "Port " << port << " OPEN\n";
                    add_result(port, "OPEN", "");
                }
                else if (ec == asio::error::connection_refused) {
                    add_result(port, "CLOSED", "");
                }
                else {
                    add_result(port, "FILTERED", ec.message());
                }

                socket->close();
                finish_one();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                start_next();
            });
    }

    void add_result(int port, std::string status, std::string details = "") {
        std::lock_guard<std::mutex> lock(results_mutex);
        results.push_back({port, std::move(status), std::move(details)});
    }

    void finish_one() {
        --active_count;
        ++done_count;
        if (done_count % 200 == 0) {
            std::cerr << "[Progress: " << done_count << "/" << total_ports << "]\n";
        }
    }

private:
    asio::io_context& io_;
    ScanConfig cfg_;
    std::mutex mutex_;
    std::atomic<int> active_count;
    std::atomic<int> done_count;
    size_t total_ports = 0;
    std::chrono::steady_clock::time_point start_time;

    std::mutex results_mutex;
    std::vector<PortResult> results;
};

int main(int argc, char* argv[]) {
    std::cerr << std::unitbuf;

    auto cfg = parse_args(argc, argv);
    if (cfg.target.empty() || cfg.ports.empty()) {
        std::cerr << "Usage: " << argv[0] << " --target <host> --ports <start>-<end>\n";
        std::cerr << "Example: " << argv[0] << " --target 127.0.0.1 --ports 1-1024\n";
        return 1;
    }

    try {
        asio::io_context io;
        PortScanner scanner(io, std::move(cfg));
        scanner.start();

        io.run();

        scanner.print_summary();
    }
    catch (const std::exception& e) {
        std::cerr << "Exception: " << e.what() << "\n";
        return 1;
    }

    return 0;
}