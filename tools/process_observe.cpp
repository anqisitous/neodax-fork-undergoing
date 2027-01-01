// Observe a process from the outside and write a REST-like timeline.
// C++17 / POSIX only: no shell, perl, or Python is required.

#include <sys/types.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>
#include <errno.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

long long utc_ms() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

long long elapsed_ms(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start)
        .count();
}

std::string hex_encode(const std::string &value) {
    static const char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(value.size() * 2);
    for (unsigned char c : value) {
        out.push_back(digits[c >> 4]);
        out.push_back(digits[c & 15]);
    }
    return out;
}

std::string join_fields(const std::vector<std::string> &fields) {
    std::string out;
    for (const std::string &field : fields) {
        if (!out.empty()) out += ';';
        out += field;
    }
    return out;
}

bool truncate_file(const std::string &path) {
    int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return false;
    return close(fd) == 0;
}

long long file_size(const std::string &path) {
    if (path.empty()) return 0;
    struct stat st {};
    if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return 0;
    return static_cast<long long>(st.st_size);
}

bool read_lines(const std::string &path, std::vector<std::string> &lines) {
    std::ifstream in(path, std::ios::in | std::ios::binary);
    if (!in) return false;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
    return true;
}

void usage() {
    std::cerr
        << "Usage:\n"
        << "  process_observe --run OUT.rest [INTERVAL] -- COMMAND [ARG ...]\n"
        << "  process_observe --attach PID OUT.rest [STDOUT.rest] [STDERR.rest] [INTERVAL] [SAMPLES]\n"
        << "  process_observe --scan OUT.rest.idx.tsv [KIND]\n"
        << "  process_observe --scan-rest OUT.rest [KIND]\n";
}

bool positive_seconds(const std::string &text, double &value) {
    if (text.empty()) return false;
    char *end = nullptr;
    errno = 0;
    value = std::strtod(text.c_str(), &end);
    return errno == 0 && end == text.c_str() + text.size() && std::isfinite(value) && value > 0;
}

bool positive_pid(const std::string &text, pid_t &value) {
    if (text.empty()) return false;
    char *end = nullptr;
    errno = 0;
    long v = std::strtol(text.c_str(), &end, 10);
    if (errno != 0 || end != text.c_str() + text.size() || v <= 0) return false;
    value = static_cast<pid_t>(v);
    return true;
}

bool nonnegative_int(const std::string &text, int &value) {
    if (text.empty()) return false;
    char *end = nullptr;
    errno = 0;
    long v = std::strtol(text.c_str(), &end, 10);
    if (errno != 0 || end != text.c_str() + text.size() || v < 0 || v > 1000000000) return false;
    value = static_cast<int>(v);
    return true;
}

struct ProcessInfo {
    bool present = false;
    std::string raw;
    std::string state = "unknown";
};

// Invoke ps directly.  This deliberately does not use popen/system().
ProcessInfo inspect_process(pid_t pid) {
    ProcessInfo result;
    int fds[2];
    if (pipe(fds) != 0) return result;
    pid_t child = fork();
    if (child < 0) {
        close(fds[0]);
        close(fds[1]);
        return result;
    }
    if (child == 0) {
        close(fds[0]);
        if (dup2(fds[1], STDOUT_FILENO) < 0) _exit(127);
        int nullfd = open("/dev/null", O_WRONLY);
        if (nullfd >= 0) {
            (void)dup2(nullfd, STDERR_FILENO);
            close(nullfd);
        }
        close(fds[1]);
        std::string pid_text = std::to_string(pid);
        execlp("ps", "ps", "-p", pid_text.c_str(), "-o",
               "pid=,etime=,state=,%cpu=,%mem=,command=", static_cast<char *>(nullptr));
        _exit(127);
    }

    close(fds[1]);
    std::string data;
    char buffer[4096];
    for (;;) {
        ssize_t got = read(fds[0], buffer, sizeof(buffer));
        if (got > 0) data.append(buffer, static_cast<size_t>(got));
        else if (got < 0 && errno == EINTR) continue;
        else break;
    }
    close(fds[0]);
    int status = 0;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) return result;
    while (!data.empty() && (data.back() == '\n' || data.back() == '\r')) data.pop_back();
    if (data.empty()) return result;

    result.present = true;
    result.raw = data;
    std::istringstream is(data);
    std::string pid_text, etime, state, cpu, mem;
    is >> pid_text >> etime >> state >> cpu >> mem;
    if (!state.empty()) result.state = state;
    return result;
}

class Timeline {
public:
    Timeline(const std::string &observation, Clock::time_point start)
        : observation_(observation), index_(observation + ".idx.tsv"), start_(start) {}

    bool open() {
        if (!truncate_file(observation_) || !truncate_file(index_)) return false;
        rest_.open(observation_, std::ios::out | std::ios::app | std::ios::binary);
        index_out_.open(index_, std::ios::out | std::ios::app | std::ios::binary);
        return rest_.is_open() && index_out_.is_open();
    }

    bool record(const std::string &kind, const std::vector<std::string> &fields) {
        const long long now = utc_ms();
        const long long elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                                      Clock::now() - start_)
                                      .count();
        std::ostringstream rest;
        rest << "KIND " << kind << '\n'
             << "UTC_MS " << now << '\n'
             << "ELAPSED_MS " << elapsed << '\n';
        for (const std::string &field : fields) rest << field << '\n';
        rest << "###\n";
        rest_ << rest.str();
        rest_.flush();

        index_out_ << now << '\t' << elapsed << '\t' << kind << '\t'
                   << hex_encode(join_fields(fields)) << '\n';
        index_out_.flush();
        return rest_.good() && index_out_.good();
    }

    long long elapsed() const { return elapsed_ms(start_); }
    const std::string &index_path() const { return index_; }

private:
    std::string observation_;
    std::string index_;
    Clock::time_point start_;
    std::ofstream rest_;
    std::ofstream index_out_;
};

void stop_child(pid_t pid) {
    if (pid <= 0) return;
    (void)kill(pid, SIGTERM);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
}

pid_t launch_command(const std::vector<std::string> &command,
                     const std::string &stdout_path, const std::string &stderr_path) {
    int outfd = open(stdout_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (outfd < 0) return -1;
    int errfd = open(stderr_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (errfd < 0) {
        close(outfd);
        return -1;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(outfd);
        close(errfd);
        return -1;
    }
    if (pid == 0) {
        if (dup2(outfd, STDOUT_FILENO) < 0 || dup2(errfd, STDERR_FILENO) < 0) _exit(127);
        close(outfd);
        close(errfd);
        std::vector<char *> argv;
        argv.reserve(command.size() + 1);
        for (const std::string &arg : command) argv.push_back(const_cast<char *>(arg.c_str()));
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        _exit(127);
    }
    close(outfd);
    close(errfd);
    return pid;
}

int command_status(int status) {
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 1;
}

std::string assessment_for(const ProcessInfo &process, int idle) {
    if (!process.present) return "state-needs-review";
    if (!process.state.empty() && process.state[0] == 'R') return "running";
    if (!process.state.empty() && process.state[0] == 'U') return "uninterruptible-wait";
    if (!process.state.empty() && process.state[0] == 'S') {
        return idle >= 5 ? "sleeping-with-no-output" : "sleeping";
    }
    return "state-needs-review";
}

int run_command(const std::string &observation, double interval,
                const std::string &interval_text, const std::vector<std::string> &command) {
    const std::string stdout_path = observation + ".stdout.rest";
    const std::string stderr_path = observation + ".stderr.rest";
    Timeline timeline(observation, Clock::now());
    if (!timeline.open()) {
        std::cerr << "cannot write observation: " << observation << '\n';
        return 2;
    }
    pid_t pid = launch_command(command, stdout_path, stderr_path);
    if (pid < 0) {
        std::cerr << "cannot launch command\n";
        return 2;
    }
    if (!timeline.record("start", {"MODE run", "PID " + std::to_string(pid),
                                   "INTERVAL_SECONDS " + interval_text})) {
        stop_child(pid);
        return 2;
    }

    int samples = 0;
    int idle = 0;
    long long last_out = -1, last_err = -1;
    int status = 0;
    for (;;) {
        pid_t waited;
        do { waited = waitpid(pid, &status, WNOHANG); } while (waited < 0 && errno == EINTR);
        if (waited == pid) break;
        if (waited < 0) {
            std::cerr << "waitpid failed: " << std::strerror(errno) << '\n';
            stop_child(pid);
            return 1;
        }

        ProcessInfo process = inspect_process(pid);
        const long long out_size = file_size(stdout_path);
        const long long err_size = file_size(stderr_path);
        if (out_size == last_out && err_size == last_err) ++idle;
        else idle = 0;
        const std::string assessment = assessment_for(process, idle);
        if (!timeline.record("sample",
                {"ASSESSMENT " + assessment,
                 "STDOUT_BYTES " + std::to_string(out_size),
                 "STDERR_BYTES " + std::to_string(err_size),
                 "NO_OUTPUT_CHANGE_SAMPLES " + std::to_string(idle),
                 "PROCESS " + process.raw,
                 "NOTE sleeping-with-no-output can be a normal wait; inspect the process output and open resources before calling it stuck"})) {
            stop_child(pid);
            return 2;
        }
        ++samples;
        last_out = out_size;
        last_err = err_size;
        std::this_thread::sleep_for(std::chrono::duration<double>(interval));
    }

    if (!timeline.record("process_exit", {"PID " + std::to_string(pid),
                                          "SAMPLES " + std::to_string(samples)})) return 2;
    const int rc = command_status(status);
    if (!timeline.record("command_exit",
            {"PID " + std::to_string(pid), "EXIT_CODE " + std::to_string(rc),
             "ELAPSED_TOTAL_MS " + std::to_string(timeline.elapsed()),
             "STDOUT_FILE " + stdout_path, "STDERR_FILE " + stderr_path,
             "IDX_FILE " + timeline.index_path()})) return 2;
    return rc;
}

int attach_process(pid_t pid, const std::string &observation,
                   const std::string &stdout_path, const std::string &stderr_path,
                   double interval, const std::string &interval_text, int max_samples) {
    Timeline timeline(observation, Clock::now());
    if (!timeline.open()) {
        std::cerr << "cannot write observation: " << observation << '\n';
        return 2;
    }
    if (!timeline.record("start", {"MODE attach", "PID " + std::to_string(pid),
                                   "INTERVAL_SECONDS " + interval_text})) return 2;

    int samples = 0;
    int idle = 0;
    long long last_out = -1, last_err = -1;
    for (;;) {
        ProcessInfo process = inspect_process(pid);
        if (!process.present || (!process.state.empty() && process.state[0] == 'Z')) {
            if (!timeline.record("process_exit", {"PID " + std::to_string(pid),
                                                  "SAMPLES " + std::to_string(samples)})) return 2;
            break;
        }
        const long long out_size = file_size(stdout_path);
        const long long err_size = file_size(stderr_path);
        if (out_size == last_out && err_size == last_err) ++idle;
        else idle = 0;
        if (!timeline.record("sample",
                {"ASSESSMENT " + assessment_for(process, idle),
                 "STDOUT_BYTES " + std::to_string(out_size),
                 "STDERR_BYTES " + std::to_string(err_size),
                 "NO_OUTPUT_CHANGE_SAMPLES " + std::to_string(idle),
                 "PROCESS " + process.raw,
                 "NOTE sleeping-with-no-output can be a normal wait; inspect the process output and open resources before calling it stuck"})) return 2;
        ++samples;
        last_out = out_size;
        last_err = err_size;
        if (max_samples > 0 && samples >= max_samples) {
            if (!timeline.record("observation_limit", {"SAMPLES " + std::to_string(samples),
                                                       "PID " + std::to_string(pid)})) return 2;
            break;
        }
        std::this_thread::sleep_for(std::chrono::duration<double>(interval));
    }
    return timeline.record("attach_end",
            {"SAMPLES " + std::to_string(samples), "PID " + std::to_string(pid),
             "ELAPSED_TOTAL_MS " + std::to_string(timeline.elapsed()),
             "IDX_FILE " + timeline.index_path()}) ? 0 : 2;
}

bool third_tsv_column(const std::string &line, std::string &column) {
    const size_t first = line.find('\t');
    if (first == std::string::npos) return false;
    const size_t second = line.find('\t', first + 1);
    if (second == std::string::npos) return false;
    const size_t third = line.find('\t', second + 1);
    column = line.substr(second + 1, third == std::string::npos ? std::string::npos : third - second - 1);
    return true;
}

bool scan_hex_once(const std::string &path, const std::string &want, size_t &records) {
    std::vector<std::string> lines;
    if (!read_lines(path, lines)) return false;
    records = 0;
    for (const std::string &line : lines) {
        if (want.empty()) {
            ++records;
        } else {
            std::string kind;
            if (third_tsv_column(line, kind) && kind == want) ++records;
        }
    }
    return true;
}

bool scan_rest_once(const std::string &path, const std::string &want, size_t &records) {
    std::vector<std::string> lines;
    if (!read_lines(path, lines)) return false;
    records = 0;
    std::string kind;
    bool hit = false;
    for (const std::string &line : lines) {
        if (line.rfind("KIND ", 0) == 0) {
            kind = line.substr(5);
            hit = want.empty() || kind == want;
        } else if (line.rfind("###", 0) == 0 && hit) {
            ++records;
        }
    }
    return true;
}

template <typename Scan>
int measured_scan(const std::string &path, const std::string &mode, Scan scan) {
    long long best = -1;
    size_t records = 0;
    for (int i = 0; i < 5; ++i) {
        size_t current = 0;
        const auto begin = Clock::now();
        if (!scan(current)) {
            std::cerr << "cannot read: " << path << '\n';
            return 2;
        }
        const long long ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - begin).count();
        if (best < 0 || ms < best) best = ms;
        records = current;
    }
    std::cout << "SCAN\tmode=" << mode << "\tfile=" << path << "\trecords=" << records
              << "\tms=" << best << " (5回の実測の最速)\n";
    return 0;
}

} // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        usage();
        return 2;
    }
    const std::string mode = argv[1];
    if (mode == "--scan" || mode == "--scan-rest") {
        if (argc < 3 || argc > 4) {
            usage();
            return 2;
        }
        const std::string path = argv[2];
        const std::string want = argc == 4 ? argv[3] : "";
        struct stat st {};
        if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
            std::cerr << (mode == "--scan" ? "索引が無い: " : "観測ファイルが無い: ") << path << '\n';
            return 2;
        }
        if (mode == "--scan") {
            return measured_scan(path, "hex", [&](size_t &n) { return scan_hex_once(path, want, n); });
        }
        return measured_scan(path, "rest", [&](size_t &n) { return scan_rest_once(path, want, n); });
    }

    if (mode == "--run") {
        if (argc < 5) {
            usage();
            return 2;
        }
        const std::string observation = argv[2];
        int index = 3;
        double interval = 1;
        std::string interval_text = "1";
        if (index < argc && std::strcmp(argv[index], "--") != 0) {
            interval_text = argv[index++];
            if (!positive_seconds(interval_text, interval)) {
                usage();
                return 2;
            }
        }
        if (index >= argc || std::strcmp(argv[index], "--") != 0 || index + 1 >= argc) {
            usage();
            return 2;
        }
        ++index;
        std::vector<std::string> command;
        for (; index < argc; ++index) command.emplace_back(argv[index]);
        return run_command(observation, interval, interval_text, command);
    }

    if (mode == "--attach") {
        if (argc < 4 || argc > 8) {
            usage();
            return 2;
        }
        pid_t pid = 0;
        if (!positive_pid(argv[2], pid)) {
            std::cerr << "PID must be numeric\n";
            return 2;
        }
        const std::string observation = argv[3];
        const std::string stdout_path = argc > 4 ? argv[4] : "";
        const std::string stderr_path = argc > 5 ? argv[5] : "";
        const std::string interval_text = argc > 6 ? argv[6] : "1";
        double interval = 1;
        if (!positive_seconds(interval_text, interval)) {
            std::cerr << "INTERVAL must be positive\n";
            return 2;
        }
        int max_samples = 0;
        if (argc > 7 && !nonnegative_int(argv[7], max_samples)) {
            std::cerr << "SAMPLES must be a non-negative integer\n";
            return 2;
        }
        return attach_process(pid, observation, stdout_path, stderr_path, interval, interval_text, max_samples);
    }

    usage();
    return 2;
}
