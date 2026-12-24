#include "EngineProcess.h"

#include <algorithm>
#include <deque>
#include <filesystem>
#include <utility>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace unison {

namespace {

std::vector<std::string> parseStringArray(const json::Value* v) {
    std::vector<std::string> out;
    if (!v || !v->isArray()) return out;
    for (const auto& el : v->asArray()) {
        if (el.isString()) out.push_back(el.asString());
    }
    return out;
}

ProfileInfo parseProfileInfo(const json::Value& v) {
    ProfileInfo info;
    if (auto* g = v.get("gui_compatible")) info.guiCompatible = g->asBool(false);
    if (auto* problems = v.get("gui_problems"); problems && problems->isArray()) {
        for (const auto& el : problems->asArray()) {
            ProfileProblem p;
            if (auto* r = el.get("reason")) p.reason = r->asString();
            if (auto* l = el.get("line")) p.line = l->asInt();
            if (auto* s = el.get("setting")) p.setting = s->asString();
            info.problems.push_back(std::move(p));
        }
    }
    if (auto* n = v.get("name")) info.name = n->asString();
    if (auto* l = v.get("label")) info.label = l->asString();
    if (auto* k = v.get("key")) info.key = k->asString();
    info.roots = parseStringArray(v.get("roots"));
    if (auto* pairs = v.get("pairs"); pairs && pairs->isArray()) {
        for (const auto& el : pairs->asArray()) {
            FolderPair fp;
            if (auto* lf = el.get("left")) fp.left = lf->asString();
            if (auto* rt = el.get("right")) fp.right = rt->asString();
            if (!fp.left.empty() || !fp.right.empty()) info.pairs.push_back(std::move(fp));
        }
    }
    if (info.pairs.empty() && info.roots.size() >= 2) {
        info.pairs.push_back(FolderPair{info.roots[0], info.roots[1]});
    }
    info.settings.ignorePatterns  = parseStringArray(v.get("ignore"));
    info.settings.includePatterns = parseStringArray(v.get("ignorenot"));
    if (auto* b = v.get("confirm_big_deletes")) info.settings.confirmBigDeletes = b->asBool(true);
    if (auto* b = v.get("confirm_merge")) info.settings.confirmMerge = b->asBool(false);
    if (auto* b = v.get("auto")) info.settings.autoAccept = b->asBool(false);
    if (auto* b = v.get("sync_times")) info.settings.syncTimes = b->asBool(true);
    if (auto* b = v.get("ignore_archives")) info.settings.ignoreArchives = b->asBool(false);
    if (auto* b = v.get("open_each_file")) info.settings.openEachFile = b->asBool(false);
    if (auto* c = v.get("compare_by")) info.settings.compareBy = compareByFromString(c->asString());
    if (auto* b = v.get("detect_moves")) info.settings.detectMoves = b->asBool(false);
    // Null in jobs saved before the setting existed, which then use it
    if (auto* b = v.get("recycle_bin")) info.settings.recycleBin = b->asBool(true);
    if (auto* f = v.get("recycle_folder")) info.settings.recycleFolder = f->asString();
    if (auto* t = v.get("time_shift")) info.settings.timeShift = t->asString();
    if (auto* p = v.get("parallel_hash")) info.settings.parallelReads = parallelReadsFromString(p->asString());
    if (auto* m = v.get("sync_mode")) info.settings.syncMode = syncModeFromString(m->asString());
    if (auto* x = v.get("min_size_value")) info.settings.minSizeValue = x->asInt64(0);
    if (auto* x = v.get("min_size_unit")) info.settings.minSizeUnit = sizeUnitFromString(x->asString());
    if (auto* x = v.get("max_size_value")) info.settings.maxSizeValue = x->asInt64(0);
    if (auto* x = v.get("max_size_unit")) info.settings.maxSizeUnit = sizeUnitFromString(x->asString());
    if (auto* x = v.get("time_span_kind")) info.settings.timeSpanKind = timeSpanKindFromString(x->asString());
    if (auto* x = v.get("time_span_days")) info.settings.timeSpanDays = std::max(1, x->asInt(7));
    return info;
}

// These move strings out of the parsed response. Members with no information
// are left out of items, see ADR-0005.
DirChild parseDirChild(json::Value& v) {
    DirChild c;
    if (auto* n = v.get("name")) c.name = n->takeString();
    if (auto* t = v.get("type")) c.type = t->takeString();
    if (auto* s = v.get("status")) c.status = s->takeString();
    if (auto* sz = v.get("size_bytes")) c.sizeBytes = sz->asInt64();
    if (auto* cnt = v.get("item_count")) c.itemCount = cnt->asInt();
    if (auto* mt = v.get("mtime"); mt && mt->isNumber()) c.mtime = mt->asDouble();
    if (auto* kids = v.get("children"); kids && kids->isArray()) {
        c.children.reserve(kids->asArray().size());
        for (auto& el : std::get<json::Array>(kids->data)) {
            if (el.isObject()) c.children.push_back(parseDirChild(el));
        }
    }
    return c;
}

ReplicaState parseReplicaState(json::Value& v) {
    ReplicaState rs;
    if (auto* t = v.get("type")) rs.type = t->takeString();
    if (auto* s = v.get("status")) rs.status = s->takeString();
    if (auto* m = v.get("moved_path")) rs.movedPath = m->takeString();
    if (auto* sz = v.get("size_bytes")) rs.sizeBytes = sz->asInt64();
    if (auto* cnt = v.get("item_count")) rs.itemCount = cnt->asInt();
    if (auto* mt = v.get("mtime"); mt && mt->isNumber()) rs.mtime = mt->asDouble();
    if (auto* d = v.get("attributes")) rs.attributes = d->takeString();
    rs.errors = parseStringArray(v.get("errors"));
    if (auto* kids = v.get("children"); kids && kids->isArray()) {
        rs.children.reserve(kids->asArray().size());
        for (auto& el : std::get<json::Array>(kids->data)) {
            if (el.isObject()) rs.children.push_back(parseDirChild(el));
        }
    }
    if (auto* tr = v.get("children_truncated")) rs.childrenTruncated = tr->asInt();
    return rs;
}

FolderChange parseFolderChange(json::Value& v) {
    FolderChange c;
    if (auto* x = v.get("path")) c.path = x->takeString();
    if (auto* x = v.get("old_path")) c.oldPath = x->takeString();
    if (auto* x = v.get("moved_path")) c.movedPath = x->takeString();
    if (auto* x = v.get("status")) c.status = x->takeString();
    if (auto* x = v.get("type")) c.type = x->takeString();
    if (auto* x = v.get("size_bytes")) c.sizeBytes = x->asInt64();
    if (auto* x = v.get("old_size_bytes")) c.oldSizeBytes = x->asInt64();
    if (auto* x = v.get("item_count")) c.itemCount = x->asInt();
    if (auto* x = v.get("mtime"); x && x->isNumber()) c.mtime = x->asDouble();
    if (auto* x = v.get("old_mtime"); x && x->isNumber()) c.oldMtime = x->asDouble();
    return c;
}

ReconItem parseReconItem(json::Value& v) {
    ReconItem ri;
    if (auto* x = v.get("index")) ri.index = x->asInt();
    if (auto* x = v.get("path")) ri.path = x->takeString();
    if (auto* x = v.get("kind")) ri.kind = x->takeString();
    if (ri.kind.empty()) ri.kind = "different";
    if (auto* x = v.get("problem")) ri.problem = x->takeString();
    if (auto* x = v.get("direction")) ri.direction = x->takeString();
    if (auto* x = v.get("default_direction")) ri.defaultDirection = x->takeString();
    if (ri.defaultDirection.empty()) ri.defaultDirection = ri.direction;
    if (auto* x = v.get("conflict_reason")) ri.conflictReason = x->takeString();
    if (auto* x = v.get("is_conflict")) ri.isConflict = x->asBool();
    if (auto* x = v.get("is_deletion")) ri.isDeletion = x->asBool();
    if (auto* x = v.get("forced")) ri.forced = x->asBool();
    if (auto* x = v.get("partial")) ri.partial = x->asBool();
    if (auto* x = v.get("size_bytes")) ri.sizeBytes = x->asInt64();
    for (const auto& direction : parseStringArray(v.get("renames")))
        (direction == "left_to_right" ? ri.renamesToRight : ri.renamesToLeft) = true;
    if (auto* x = v.get("changes"); x && x->isArray()) {
        ri.changes.reserve(x->asArray().size());
        for (auto& el : std::get<json::Array>(x->data))
            if (el.isObject()) ri.changes.push_back(parseFolderChange(el));
    }
    if (auto* x = v.get("changes_truncated")) ri.changesTruncated = x->asInt();
    if (auto* x = v.get("bytes_to_right")) ri.bytesToRight = x->asInt64();
    if (auto* x = v.get("bytes_to_left")) ri.bytesToLeft = x->asInt64();
    if (auto* x = v.get("entries")) ri.entries = x->asInt();
    if (auto* x = v.get("discards")) {
        const auto parse = [x](const char* direction, Discards& out) {
            const auto* d = x->get(direction);
            if (!d) return;
            if (auto* n = d->get("bin")) out.bin = n->asInt();
            if (auto* n = d->get("folder")) out.folder = n->asInt();
            if (auto* n = d->get("permanent")) out.permanent = n->asInt();
        };
        parse("left_to_right", ri.discardsRight);
        parse("right_to_left", ri.discardsLeft);
    }
    if (auto* x = v.get("file_type")) ri.fileType = x->takeString();
    if (auto* x = v.get("root1"); x && x->isObject()) ri.root1 = parseReplicaState(*x);
    if (auto* x = v.get("root2"); x && x->isObject()) ri.root2 = parseReplicaState(*x);
    return ri;
}

std::vector<ReconItem> parseReconItems(json::Value* v) {
    std::vector<ReconItem> out;
    if (!v || !v->isArray()) return out;
    out.reserve(v->asArray().size());
    for (auto& el : std::get<json::Array>(v->data)) {
        out.push_back(parseReconItem(el));
    }
    return out;
}

SyncSummary parseSummary(const json::Value* v) {
    SyncSummary s;
    if (!v || !v->isObject()) return s;
    if (auto* x = v->get("updates_to_do")) s.updatesToDo = x->asInt();
    if (auto* x = v->get("skipped")) s.skipped = x->asInt();
    if (auto* x = v->get("bytes_to_root1")) s.bytesToRoot1 = x->asInt64();
    if (auto* x = v->get("bytes_to_root2")) s.bytesToRoot2 = x->asInt64();
    if (auto* x = v->get("total_bytes")) s.totalBytes = x->asInt64();
    return s;
}

std::vector<EqualItem> parseEqualItems(json::Value* v) {
    std::vector<EqualItem> out;
    if (!v || !v->isArray()) return out;
    out.reserve(v->asArray().size());
    for (auto& el : std::get<json::Array>(v->data)) {
        if (!el.isObject()) continue;
        EqualItem ei;
        if (auto* p = el.get("path")) ei.path = p->takeString();
        if (auto* t = el.get("type")) ei.type = t->takeString();
        if (auto* sz = el.get("size_bytes")) ei.sizeBytes = sz->asInt64();
        if (auto* mt = el.get("mtime"); mt && mt->isNumber()) ei.mtime = mt->asDouble();
        out.push_back(std::move(ei));
    }
    return out;
}

IgnoreResult parseIgnoreResult(json::Value&& res) {
    IgnoreResult out;
    if (auto* x = res.get("pattern")) out.pattern = x->asString();
    if (auto* x = res.get("persisted")) out.persisted = x->asBool();
    out.items      = parseReconItems(res.get("items"));
    out.summary    = parseSummary(res.get("summary"));
    out.equalItems = parseEqualItems(res.get("equal_items"));
    if (auto* x = res.get("equal_count")) out.equalCount = x->asInt(0);
    if (auto* x = res.get("equal_bytes")) out.equalBytes = x->asInt64(0);
    return out;
}

#ifdef _WIN32
std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(needed, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), needed);
    return w;
}

std::wstring quoteWinArg(const std::wstring& arg) {
    if (arg.find_first_of(L" \t\"") == std::wstring::npos && !arg.empty()) return arg;
    std::wstring out = L"\"";
    size_t backslashes = 0;
    for (wchar_t c : arg) {
        if (c == L'\\') {
            ++backslashes;
        } else if (c == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
            backslashes = 0;
        } else {
            out.append(backslashes, L'\\');
            backslashes = 0;
            out.push_back(c);
        }
    }
    out.append(backslashes * 2, L'\\');
    out.push_back(L'"');
    return out;
}
#endif

} // namespace

#ifdef _WIN32
struct EngineProcess::SyncPrimitives {
    CRITICAL_SECTION writeCs{};
    CONDITION_VARIABLE writable = CONDITION_VARIABLE_INIT;
    std::deque<std::pair<int64_t, std::string>> writes;
    bool closePipes = false;
    CRITICAL_SECTION pendingCs{};
    SyncPrimitives() {
        InitializeCriticalSection(&writeCs);
        InitializeCriticalSection(&pendingCs);
    }
    ~SyncPrimitives() {
        DeleteCriticalSection(&writeCs);
        DeleteCriticalSection(&pendingCs);
    }
};

struct ScopedLock {
    CRITICAL_SECTION* cs;
    explicit ScopedLock(CRITICAL_SECTION& c) : cs(&c) { EnterCriticalSection(cs); }
    ~ScopedLock() { LeaveCriticalSection(cs); }
};

unsigned long __stdcall EngineProcess::winReaderEntry(void* param) {
    static_cast<EngineProcess*>(param)->readerLoop();
    return 0;
}

unsigned long __stdcall EngineProcess::winWriterEntry(void* param) {
    static_cast<EngineProcess*>(param)->writerLoop();
    return 0;
}

// Keep handles and session state alive until both
// threads exit, including when shutdown races the start of a blocking call.
static void joinPipeThread(void*& thread) {
    if (!thread) return;
    while (WaitForSingleObject(thread, 25) == WAIT_TIMEOUT)
        CancelSynchronousIo(thread);
    CloseHandle(thread);
    thread = nullptr;
}
#else
struct EngineProcess::SyncPrimitives {
    std::mutex writeMu;
    std::mutex pendingMu;
    std::thread reader;
};
#endif

EngineProcess::EngineProcess(std::string executablePath, Dispatcher postToUi)
    : exePath_(std::move(executablePath)), post_(std::move(postToUi)), sync_(std::make_unique<SyncPrimitives>()) {}

EngineProcess::~EngineProcess() { stop(); }

void EngineProcess::post(std::function<void()> fn) {
    // Queued UI events (including disconnect) belong to one engine only.
    post_([session = std::weak_ptr<int>(session_), fn = std::move(fn)] {
        if (!session.expired()) fn();
    });
}

std::string EngineProcess::findDefaultExecutable(const char* argv0) {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path exeDir;
    if (argv0 && argv0[0] != '\0') {
        exeDir = fs::absolute(fs::path(argv0), ec).parent_path();
    }
#ifdef _WIN32
    const char* exeName = "unison.exe";
#else
    const char* exeName = "unison";
#endif
    if (!exeDir.empty()) {
        fs::path sibling = exeDir / exeName;
        if (fs::exists(sibling, ec)) return sibling.string();
        // Developer build tree convenience: gui/build/bin -> repo/_build/default/src/linktext.exe
        fs::path dev1 = exeDir / ".." / ".." / ".." / "_build" / "default" / "src" / "linktext.exe";
        if (fs::exists(dev1, ec)) return fs::weakly_canonical(dev1, ec).string();
        fs::path dev2 = exeDir / ".." / ".." / "_build" / "default" / "src" / "linktext.exe";
        if (fs::exists(dev2, ec)) return fs::weakly_canonical(dev2, ec).string();
    }
    fs::path cwdDev = fs::path("_build") / "default" / "src" / "linktext.exe";
    if (fs::exists(cwdDev, ec)) return fs::absolute(cwdDev, ec).string();
    return exeName;
}

bool EngineProcess::start(std::string& errorOut) {
    if (running_.load()) return true;
    if (session_) stop();
    session_ = std::make_shared<int>();
    stopping_.store(false);

#ifdef _WIN32
    SECURITY_ATTRIBUTES sa{};
    sa.nLength        = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE childStdinR = nullptr, childStdinW = nullptr;
    HANDLE childStdoutR = nullptr, childStdoutW = nullptr;
    constexpr DWORD kPipeBufferBytes = 65536;
    if (!CreatePipe(&childStdinR, &childStdinW, &sa, kPipeBufferBytes)) {
        errorOut = "CreatePipe(stdin) failed";
        return false;
    }
    if (!CreatePipe(&childStdoutR, &childStdoutW, &sa, kPipeBufferBytes)) {
        CloseHandle(childStdinR);
        CloseHandle(childStdinW);
        errorOut = "CreatePipe(stdout) failed";
        return false;
    }
    SetHandleInformation(childStdinW, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(childStdoutR, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb         = sizeof(si);
    si.dwFlags    = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput  = childStdinR;
    si.hStdOutput = childStdoutW;
    si.hStdError  = GetStdHandle(STD_ERROR_HANDLE);

    PROCESS_INFORMATION pi{};
    std::wstring cmd = quoteWinArg(utf8ToWide(exePath_)) + L" -ui ipc";
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);

    CloseHandle(childStdinR);
    CloseHandle(childStdoutW);

    if (!ok) {
        DWORD err = GetLastError();
        CloseHandle(childStdinW);
        CloseHandle(childStdoutR);
        errorOut = "Failed to start Unison engine ('" + exePath_ + "', Win32 error " + std::to_string(err) + ")";
        return false;
    }

    CloseHandle(pi.hThread);
    processHandle_ = pi.hProcess;
    stdinWrite_    = childStdinW;
    stdoutRead_    = childStdoutR;
#else
    int inPipe[2], outPipe[2];
    if (pipe(inPipe) != 0 || pipe(outPipe) != 0) {
        errorOut = "pipe() failed";
        return false;
    }
    pid_t pid = fork();
    if (pid < 0) {
        errorOut = "fork() failed";
        return false;
    }
    if (pid == 0) {
        dup2(inPipe[0], STDIN_FILENO);
        dup2(outPipe[1], STDOUT_FILENO);
        close(inPipe[0]);
        close(inPipe[1]);
        close(outPipe[0]);
        close(outPipe[1]);
        execlp(exePath_.c_str(), exePath_.c_str(), "-ui", "ipc", static_cast<char*>(nullptr));
        _exit(127);
    }
    close(inPipe[0]);
    close(outPipe[1]);
    childPid_   = pid;
    stdinWrite_ = inPipe[1];
    stdoutRead_ = outPipe[0];
#endif

    running_.store(true);
#ifdef _WIN32
    sync_->closePipes = false;
    readerThread_ = CreateThread(nullptr, 0, &EngineProcess::winReaderEntry, this, 0, nullptr);
    if (readerThread_)
        writerThread_ = CreateThread(nullptr, 0, &EngineProcess::winWriterEntry, this, 0, nullptr);
    if (!writerThread_) {
        running_.store(false);
        stop();
        errorOut = "CreateThread failed";
        return false;
    }
#else
    sync_->reader = std::thread(&EngineProcess::readerLoop, this);
#endif
    return true;
}

void EngineProcess::stop() {
    if (stopping_.exchange(true)) return;
    if (running_.load()) {
        // Attempt graceful quit first
        json::Object req;
        req["id"]     = nextId_.fetch_add(1);
        req["method"] = "quit";
        req["params"] = json::Object{};
        writeLine(0, json::stringify(json::Value(std::move(req))));
    }
    closeHandles();
#ifndef _WIN32
    if (sync_->reader.joinable()) {
        sync_->reader.join();
    }
#endif
    session_.reset();
    running_.store(false);
#ifdef _WIN32
    ScopedLock lk(sync_->pendingCs);
#else
    std::lock_guard<std::mutex> lk(sync_->pendingMu);
#endif
    pending_.clear();
}

void EngineProcess::closeHandles() {
#ifdef _WIN32
    if (processHandle_) {
        HANDLE hp = static_cast<HANDLE>(processHandle_);
        if (WaitForSingleObject(hp, 500) == WAIT_TIMEOUT) {
            TerminateProcess(hp, 0);
            WaitForSingleObject(hp, 500);
        }
        CloseHandle(hp);
        processHandle_ = nullptr;
    }
    {
        ScopedLock lk(sync_->writeCs);
        sync_->closePipes = true;
        sync_->writes.clear();
        WakeConditionVariable(&sync_->writable);
    }
    joinPipeThread(writerThread_);
    joinPipeThread(readerThread_);
    if (stdinWrite_) {
        CloseHandle(static_cast<HANDLE>(stdinWrite_));
        stdinWrite_ = nullptr;
    }
    if (stdoutRead_) {
        CloseHandle(static_cast<HANDLE>(stdoutRead_));
        stdoutRead_ = nullptr;
    }
#else
    {
        std::lock_guard<std::mutex> lk(sync_->writeMu);
        if (stdinWrite_ >= 0) {
            close(stdinWrite_);
            stdinWrite_ = -1;
        }
    }
    if (childPid_ > 0) {
        int status = 0;
        if (waitpid(childPid_, &status, WNOHANG) == 0) {
            kill(childPid_, SIGTERM);
            waitpid(childPid_, &status, 0);
        }
        childPid_ = -1;
    }
    if (stdoutRead_ >= 0) {
        close(stdoutRead_);
        stdoutRead_ = -1;
    }
#endif
}

void EngineProcess::writeLine(int64_t id, std::string line) {
    line += '\n';
#ifdef _WIN32
    // A direction list can exceed the pipe buffer. Never wait for the
    // engine to read stdin on the UI thread, even for abort or quit.
    ScopedLock lk(sync_->writeCs);
    sync_->writes.emplace_back(id, std::move(line));
    WakeConditionVariable(&sync_->writable);
#else
    std::lock_guard<std::mutex> lk(sync_->writeMu);
    size_t offset = 0;
    while (offset < line.size()) {
        ssize_t n = write(stdinWrite_, line.data() + offset, line.size() - offset);
        if (n <= 0) return failWrite(id);
        offset += static_cast<size_t>(n);
    }
#endif
}

#ifdef _WIN32
void EngineProcess::writerLoop() {
    for (;;) {
        std::pair<int64_t, std::string> request;
        {
            ScopedLock lk(sync_->writeCs);
            while (!sync_->closePipes && sync_->writes.empty())
                SleepConditionVariableCS(&sync_->writable, &sync_->writeCs, INFINITE);
            if (sync_->closePipes) return;
            request = std::move(sync_->writes.front());
            sync_->writes.pop_front();
        }
        const auto& line = request.second;
        size_t offset = 0;
        while (offset < line.size()) {
            DWORD n = 0;
            const auto size = static_cast<DWORD>(std::min<size_t>(65536, line.size() - offset));
            if (!WriteFile(stdinWrite_, line.data() + offset, size, &n, nullptr) || !n) {
                failWrite(request.first);
                break;
            }
            offset += n;
        }
    }
}
#endif

void EngineProcess::failWrite(int64_t id) {
    ErrorFn err;
    {
#ifdef _WIN32
        ScopedLock lk(sync_->pendingCs);
#else
        std::lock_guard<std::mutex> lk(sync_->pendingMu);
#endif
        auto it = pending_.find(id);
        if (it == pending_.end()) return;
        err = std::move(it->second.onError);
        pending_.erase(it);
    }
    if (err) post([err = std::move(err)] { err("io_error", "Failed to write to Unison engine stdin"); });
}

void EngineProcess::sendRequest(const std::string& method, json::Object params,
                                std::function<void(const json::Value&)> onResult, ErrorFn onErr) {
    sendCall(method, std::move(params), {std::move(onResult), nullptr, std::move(onErr)});
}

void EngineProcess::sendRequestWorker(const std::string& method, json::Object params,
                                      std::function<void(json::Value&&)> onResultWorker, ErrorFn onErr) {
    sendCall(method, std::move(params), {nullptr, std::move(onResultWorker), std::move(onErr)});
}

void EngineProcess::sendCall(const std::string& method, json::Object params, PendingCall call) {
    if (!running_.load() || stopping_.load()) {
        if (call.onError) call.onError("disconnected", "Unison engine is not running");
        return;
    }
    int64_t id = nextId_.fetch_add(1);
    {
#ifdef _WIN32
        ScopedLock lk(sync_->pendingCs);
#else
        std::lock_guard<std::mutex> lk(sync_->pendingMu);
#endif
        pending_[id] = std::move(call);
    }
    json::Object req;
    req["id"]     = id;
    req["method"] = method;
    req["params"] = json::Value(std::move(params));
    writeLine(id, json::stringify(json::Value(std::move(req))));
}

void EngineProcess::readerLoop() {
    std::string buf;
    buf.reserve(65536);
    std::vector<char> chunk(65536);
    bool valid = true;
    while (valid && !stopping_.load()) {
        size_t prevSize = buf.size();
#ifdef _WIN32
        DWORD n = 0;
        if (!stdoutRead_ ||
            !ReadFile(static_cast<HANDLE>(stdoutRead_), chunk.data(), static_cast<DWORD>(chunk.size()), &n, nullptr) ||
            n == 0) {
            break;
        }
        buf.append(chunk.data(), n);
#else
        if (stdoutRead_ < 0) break;
        ssize_t n = read(stdoutRead_, chunk.data(), chunk.size());
        if (n <= 0) break;
        buf.append(chunk.data(), static_cast<size_t>(n));
#endif
        size_t lineStart = 0;
        size_t searchPos = prevSize;
        size_t nl        = std::string::npos;
        while ((nl = buf.find('\n', searchPos)) != std::string::npos) {
            size_t lineLen = nl - lineStart;
            if (lineLen > 0 && buf[nl - 1] == '\r') --lineLen;
            if (lineLen > 0 && !stopping_.load()) {
                valid = handleLine(std::string_view(buf).substr(lineStart, lineLen));
                if (!valid) break;
            }
            lineStart = nl + 1;
            searchPos = lineStart;
        }
        if (lineStart > 0) {
            if (lineStart == buf.size()) {
                buf.clear();
            } else {
                buf.erase(0, lineStart);
            }
        }
    }
    running_.store(false);

    // Fail any in-flight requests if the engine died unexpectedly
    std::map<int64_t, PendingCall> leftover;
    {
#ifdef _WIN32
        ScopedLock lk(sync_->pendingCs);
#else
        std::lock_guard<std::mutex> lk(sync_->pendingMu);
#endif
        leftover.swap(pending_);
    }
    if (!stopping_.load()) {
        post([this, valid, leftover = std::move(leftover)]() mutable {
            const char* reason = valid ? "Unison engine process exited unexpectedly"
                                       : "Invalid response from Unison engine";
            stop();
            for (auto& [id, call] : leftover) {
                (void)id;
                if (call.onError) call.onError("disconnected", reason);
            }
            if (onDisconnected) onDisconnected(reason);
        });
    }
}

bool EngineProcess::handleLine(std::string_view line) {
    json::Value msg;
    try {
        msg = json::parse(line, &stopping_);
    } catch (const std::exception&) {
        return false;
    }
    if (!msg.isObject()) return false;

    if (auto* ev = msg.get("event"); ev && ev->isString()) {
        json::Value* data = msg.get("data");
        auto dataPtr      = std::make_shared<json::Value>(data ? std::move(*data) : json::Value(nullptr));
        std::string evName = ev->asString();
        post([this, evName = std::move(evName), dataPtr = std::move(dataPtr)] {
            dispatchEvent(evName, *dataPtr);
        });
        return true;
    }

    if (auto* idVal = msg.get("id"); idVal && idVal->isInt()) {
        if (!msg.get("result") && (!msg.get("error") || !msg.get("error")->isObject())) return false;
        int64_t id = idVal->asInt64();
        PendingCall call;
        {
#ifdef _WIN32
            ScopedLock lk(sync_->pendingCs);
#else
            std::lock_guard<std::mutex> lk(sync_->pendingMu);
#endif
            auto it = pending_.find(id);
            if (it == pending_.end()) return true;
            call = std::move(it->second);
            pending_.erase(it);
        }
        if (auto* err = msg.get("error"); err && err->isObject()) {
            std::string code    = err->get("code") ? err->get("code")->asString() : "error";
            std::string message = err->get("message") ? err->get("message")->asString() : "Unknown error";
            if (call.onError) {
                post([cb = std::move(call.onError), code = std::move(code), message = std::move(message)] {
                    cb(code, message);
                });
            }
        } else if (auto* res = msg.get("result")) {
            if (call.onResultWorker) {
                call.onResultWorker(std::move(*res));
            } else if (call.onResult) {
                auto resPtr = std::make_shared<json::Value>(std::move(*res));
                post([cb = std::move(call.onResult), resPtr = std::move(resPtr)] { cb(*resPtr); });
            }
        }
        return true;
    }
    return false;
}

void EngineProcess::dispatchEvent(const std::string& name, const json::Value& data) {
    if (name == "ready") {
        if (onReady) {
            EngineReadyInfo info;
            if (auto* x = data.get("protocol_version")) info.protocolVersion = x->asInt(1);
            if (auto* x = data.get("unison_version")) info.unisonVersion = x->asString();
            if (auto* x = data.get("unison_dir")) info.unisonDir = x->asString();
            onReady(info);
        }
    } else if (name == "status") {
        if (onStatus && data.get("message")) onStatus(data.get("message")->asString());
    } else if (name == "warning") {
        if (onWarning && data.get("message")) onWarning(data.get("message")->asString());
    } else if (name == "scan_progress") {
        if (onScanProgress) {
            ScanProgress p;
            if (auto* x = data.get("phase")) p.phase = x->asString();
            if (auto* x = data.get("root")) p.root = x->asString();
            if (auto* x = data.get("path")) p.path = x->asString();
            if (auto* x = data.get("examined")) p.examined = x->asInt64();
            onScanProgress(p);
        }
    } else if (name == "transfer_progress") {
        if (onTransferProgress) {
            TransferProgress p;
            if (auto* x = data.get("index")) p.index = x->asInt();
            if (auto* x = data.get("path")) p.path = x->asString();
            if (auto* x = data.get("item_bytes")) p.itemBytes = x->asInt64();
            if (auto* x = data.get("item_total")) p.itemTotal = x->asInt64();
            if (auto* x = data.get("items_done")) p.itemsDone = x->asInt();
            if (auto* x = data.get("items_total")) p.itemsTotal = x->asInt();
            if (auto* x = data.get("bytes_done")) p.bytesDone = x->asInt64();
            if (auto* x = data.get("bytes_total")) p.bytesTotal = x->asInt64();
            if (auto* x = data.get("percent")) p.percent = x->asDouble();
            if (auto* x = data.get("rate_bps")) p.rateBps = x->asDouble();
            if (auto* x = data.get("eta")) p.eta = x->asString();
            if (auto* x = data.get("entry_path")) p.entryPath = x->asString();
            if (auto* x = data.get("entries_done")) p.entriesDone = x->asInt();
            if (auto* x = data.get("entries_total")) p.entriesTotal = x->asInt();
            onTransferProgress(p);
        }
    } else if (name == "sync_paused") {
        if (auto* x = data.get("paused"); x && onSyncPaused) onSyncPaused(x->asBool());
    } else if (name == "item_done") {
        if (onItemDone) {
            ItemDoneEvent ev;
            if (auto* x = data.get("index")) ev.index = x->asInt();
            if (auto* x = data.get("path")) ev.path = x->asString();
            if (auto* x = data.get("status")) ev.status = x->asString();
            if (auto* x = data.get("error")) ev.error = x->asString();
            onItemDone(ev);
        }
    } else if (name == "prompt") {
        if (onPrompt) {
            PromptEvent ev;
            if (auto* x = data.get("prompt_id")) ev.promptId = x->asInt();
            if (auto* x = data.get("kind")) ev.kind = x->asString();
            if (auto* x = data.get("title")) ev.title = x->asString();
            if (auto* x = data.get("message")) ev.message = x->asString();
            else if (auto* t = data.get("text")) ev.message = t->asString();
            ev.paths = parseStringArray(data.get("paths"));
            onPrompt(ev);
        }
    }
}

void EngineProcess::listProfiles(std::function<void(std::vector<ProfileInfo>)> onOk, ErrorFn onErr) {
    sendRequest(
        "list_profiles", {},
        [cb = std::move(onOk)](const json::Value& res) {
            std::vector<ProfileInfo> list;
            if (auto* p = res.get("profiles"); p && p->isArray()) {
                for (const auto& item : p->asArray()) list.push_back(parseProfileInfo(item));
            }
            if (cb) cb(std::move(list));
        },
        std::move(onErr));
}

void EngineProcess::createProfile(const std::string& name, const std::string& root1, const std::string& root2,
                                  const std::string& label, std::function<void(ProfileInfo)> onOk, ErrorFn onErr) {
    json::Object params;
    params["name"]  = name;
    params["root1"] = root1;
    params["root2"] = root2;
    if (!label.empty()) params["label"] = label;
    sendRequest(
        "create_profile", std::move(params),
        [cb = std::move(onOk)](const json::Value& res) {
            if (cb) cb(parseProfileInfo(res));
        },
        std::move(onErr));
}

void EngineProcess::saveProfile(const ProfileInfo& profile, bool replace,
                                std::function<void(ProfileInfo)> onOk, ErrorFn onErr) {
    json::Object params;
    params["name"]      = profile.name;
    params["overwrite"] = replace;
    if (!profile.label.empty()) params["label"] = profile.label;
    json::Array pairsArr;
    for (const auto& fp : profile.pairs) {
        if (fp.left.empty() && fp.right.empty()) continue;
        json::Object p;
        p["left"]  = fp.left;
        p["right"] = fp.right;
        pairsArr.emplace_back(std::move(p));
    }
    params["pairs"] = std::move(pairsArr);
    json::Array ignArr;
    for (const auto& pat : profile.settings.ignorePatterns) {
        if (!pat.empty()) ignArr.emplace_back(pat);
    }
    params["ignore"] = std::move(ignArr);
    json::Array incArr;
    for (const auto& pat : profile.settings.includePatterns) {
        if (!pat.empty()) incArr.emplace_back(pat);
    }
    params["ignorenot"]           = std::move(incArr);
    params["confirm_big_deletes"] = profile.settings.confirmBigDeletes;
    params["confirm_merge"]       = profile.settings.confirmMerge;
    params["auto"]                = profile.settings.autoAccept;
    params["sync_times"]          = profile.settings.syncTimes;
    params["ignore_archives"]     = profile.settings.ignoreArchives;
    params["open_each_file"]      = profile.settings.openEachFile;
    params["compare_by"]          = compareByToString(profile.settings.compareBy);
    params["detect_moves"]        = profile.settings.detectMoves;
    params["recycle_bin"]         = profile.settings.recycleBin;
    params["recycle_folder"]      = profile.settings.recycleFolder;
    params["time_shift"]          = profile.settings.timeShift;
    params["parallel_hash"]       = parallelReadsToString(profile.settings.parallelReads);
    params["sync_mode"]           = syncModeToString(profile.settings.syncMode);
    params["min_size_value"]      = profile.settings.minSizeValue;
    params["min_size_unit"]       = sizeUnitToString(profile.settings.minSizeUnit);
    params["max_size_value"]      = profile.settings.maxSizeValue;
    params["max_size_unit"]       = sizeUnitToString(profile.settings.maxSizeUnit);
    params["time_span_kind"]      = timeSpanKindToString(profile.settings.timeSpanKind);
    params["time_span_days"]      = profile.settings.timeSpanDays;
    sendRequest(
        "save_profile", std::move(params),
        [cb = std::move(onOk)](const json::Value& res) {
            if (cb) cb(parseProfileInfo(res));
        },
        std::move(onErr));
}

void EngineProcess::deleteProfile(const std::string& name, std::function<void()> onOk, ErrorFn onErr) {
    json::Object params;
    params["name"] = name;
    sendRequest(
        "delete_profile", std::move(params),
        [cb = std::move(onOk)](const json::Value&) {
            if (cb) cb();
        },
        std::move(onErr));
}

void EngineProcess::openProfile(const std::string& name, std::function<void(OpenProfileResult)> onOk, ErrorFn onErr) {
    json::Object params;
    params["name"] = name;
    sendRequest(
        "open_profile", std::move(params),
        [cb = std::move(onOk)](const json::Value& res) {
            OpenProfileResult out;
            if (auto* x = res.get("profile")) out.profile = x->asString();
            if (auto* x = res.get("root1")) out.root1 = x->asString();
            if (auto* x = res.get("root2")) out.root2 = x->asString();
            if (auto* x = res.get("root1_label")) out.root1Label = x->asString();
            if (auto* x = res.get("root2_label")) out.root2Label = x->asString();
            if (auto* x = res.get("is_remote")) out.isRemote = x->asBool();
            if (cb) cb(std::move(out));
        },
        std::move(onErr));
}

void EngineProcess::openRoots(const std::string& root1, const std::string& root2, const std::vector<std::string>& prefs,
                              std::function<void(OpenProfileResult)> onOk, ErrorFn onErr, int session, bool keepSessions) {
    json::Object params;
    params["root1"] = root1;
    params["root2"] = root2;
    if (session >= 0) params["session"] = session;
    if (keepSessions) params["keep_sessions"] = true;
    if (!prefs.empty()) {
        json::Array arr;
        for (const auto& s : prefs) arr.emplace_back(s);
        params["prefs"] = std::move(arr);
    }
    sendRequest(
        "open_profile", std::move(params),
        [cb = std::move(onOk)](const json::Value& res) {
            OpenProfileResult out;
            if (auto* x = res.get("profile")) out.profile = x->asString();
            if (auto* x = res.get("root1")) out.root1 = x->asString();
            if (auto* x = res.get("root2")) out.root2 = x->asString();
            if (auto* x = res.get("root1_label")) out.root1Label = x->asString();
            if (auto* x = res.get("root2_label")) out.root2Label = x->asString();
            if (auto* x = res.get("is_remote")) out.isRemote = x->asBool();
            if (cb) cb(std::move(out));
        },
        std::move(onErr));
}

void EngineProcess::selectSession(int session, std::function<void()> onOk, ErrorFn onErr) {
    sendRequest("select_session", {{"session", session}},
                [cb = std::move(onOk)](const json::Value&) { if (cb) cb(); }, std::move(onErr));
}

void EngineProcess::closeProfile(std::function<void()> onOk, ErrorFn onErr) {
    sendRequest(
        "close_profile", {},
        [cb = std::move(onOk)](const json::Value&) {
            if (cb) cb();
        },
        std::move(onErr));
}

void EngineProcess::scan(std::function<void(ScanResult)> onOk, ErrorFn onErr, const ScanFilterParams& filter) {
    json::Object params;
    if (filter.minSizeBytes) params["min_size_bytes"] = *filter.minSizeBytes;
    if (filter.maxSizeBytes) params["max_size_bytes"] = *filter.maxSizeBytes;
    if (filter.minMtime) params["min_mtime"] = *filter.minMtime;
    sendRequestWorker(
        "scan", std::move(params),
        [this, cb = std::move(onOk)](json::Value&& res) {
            auto out            = std::make_shared<ScanResult>();
            out->items          = parseReconItems(res.get("items"));
            out->summary        = parseSummary(res.get("summary"));
            out->dangerousPaths = parseStringArray(res.get("dangerous_paths"));
            if (auto* x = res.get("any_equal_updates")) out->anyEqualUpdates = x->asBool();
            if (auto* x = res.get("found_archives")) out->foundArchives = x->asBool(true);
            if (auto* x = res.get("equal_count")) out->equalCount = x->asInt(0);
            if (auto* x = res.get("equal_bytes")) out->equalBytes = x->asInt64(0);
            if (auto* x = res.get("aborted")) out->aborted = x->asBool(false);
            out->equalItems = parseEqualItems(res.get("equal_items"));
            if (cb) {
                post([cb = std::move(cb), out = std::move(out)]() mutable { cb(std::move(*out)); });
            }
        },
        std::move(onErr));
}

void EngineProcess::setDirection(const std::vector<int>& indices, const std::string& direction,
                                 std::function<void(DirectionResult)> onOk, ErrorFn onErr) {
    json::Array arr;
    arr.reserve(indices.size());
    for (int idx : indices) arr.emplace_back(idx);
    json::Object params;
    params["indices"]   = std::move(arr);
    params["direction"] = direction;
    params["changed_only"] = true;
    sendRequestWorker(
        "set_direction", std::move(params),
        [this, cb = std::move(onOk)](json::Value&& res) {
            auto out = std::make_shared<DirectionResult>();
            if (auto* x = res.get("changed")) out->changed = x->asInt();
            out->items   = parseReconItems(res.get("items"));
            out->summary = parseSummary(res.get("summary"));
            if (cb) {
                post([cb = std::move(cb), out = std::move(out)]() mutable { cb(std::move(*out)); });
            }
        },
        std::move(onErr));
}

void EngineProcess::ignoreItem(int index, const std::string& mode, std::function<void(IgnoreResult)> onOk,
                               ErrorFn onErr) {
    json::Object params;
    params["index"] = index;
    params["mode"]  = mode;
    sendRequestWorker(
        "ignore", std::move(params),
        [this, cb = std::move(onOk)](json::Value&& res) {
            auto out = std::make_shared<IgnoreResult>(parseIgnoreResult(std::move(res)));
            if (cb) {
                post([cb = std::move(cb), out = std::move(out)]() mutable { cb(std::move(*out)); });
            }
        },
        std::move(onErr));
}

void EngineProcess::ignorePath(const std::string& relPath, const std::string& mode,
                               std::function<void(IgnoreResult)> onOk, ErrorFn onErr) {
    json::Object params;
    params["path"] = relPath;
    params["mode"] = mode;
    sendRequestWorker(
        "ignore", std::move(params),
        [this, cb = std::move(onOk)](json::Value&& res) {
            auto out = std::make_shared<IgnoreResult>(parseIgnoreResult(std::move(res)));
            if (cb) {
                post([cb = std::move(cb), out = std::move(out)]() mutable { cb(std::move(*out)); });
            }
        },
        std::move(onErr));
}

void EngineProcess::listFolder(int index, bool left, const std::string& path, int offset, int limit,
                               std::function<void(FolderPage)> onOk, ErrorFn onErr) {
    json::Object params;
    params["index"]  = index;
    params["side"]   = left ? "root1" : "root2";
    params["path"]   = path;
    params["offset"] = offset;
    params["limit"]  = limit;
    sendRequestWorker(
        "list_folder", std::move(params),
        [this, cb = std::move(onOk)](json::Value&& res) {
            auto out = std::make_shared<FolderPage>();
            if (auto* l = res.get("entries"); l && l->isArray()) {
                for (auto& el : std::get<json::Array>(l->data))
                    if (el.isObject()) out->entries.push_back(parseDirChild(el));
            }
            if (auto* x = res.get("total")) out->total = x->asInt();
            if (cb) post([cb = std::move(cb), out = std::move(out)]() mutable { cb(std::move(*out)); });
        },
        std::move(onErr));
}

void EngineProcess::countExcluded(const std::vector<FolderRef>& folders, int timeoutMs,
                                  std::function<void(std::vector<ExcludedCount>)> onOk, ErrorFn onErr) {
    json::Array list;
    for (const auto& folder : folders) {
        json::Object ref;
        ref["index"] = folder.index;
        ref["side"]  = folder.left ? "root1" : "root2";
        list.emplace_back(std::move(ref));
    }
    json::Object params;
    params["folders"]    = std::move(list);
    params["timeout_ms"] = timeoutMs;
    sendRequest(
        "count_excluded", std::move(params),
        [cb = std::move(onOk)](const json::Value& res) {
            std::vector<ExcludedCount> out;
            if (auto* l = res.get("folders"); l && l->isArray()) {
                for (const auto& el : l->asArray()) {
                    ExcludedCount count;
                    if (auto* x = el.get("count")) count.count = x->asInt();
                    if (auto* x = el.get("complete")) count.complete = x->asBool();
                    out.push_back(count);
                }
            }
            if (cb) cb(std::move(out));
        },
        std::move(onErr));
}

void EngineProcess::diffItem(int index, std::function<void(DiffResult)> onOk, ErrorFn onErr) {
    json::Object params;
    params["index"] = index;
    sendRequest(
        "diff", std::move(params),
        [cb = std::move(onOk)](const json::Value& res) {
            DiffResult out;
            if (auto* x = res.get("title")) out.title = x->asString();
            if (auto* x = res.get("text")) out.text = x->asString();
            if (cb) cb(std::move(out));
        },
        std::move(onErr));
}

void EngineProcess::sync(bool confirmBigDeletes, std::function<void(SyncResult)> onOk, ErrorFn onErr) {
    json::Object params;
    params["confirm_big_deletes"] = confirmBigDeletes;
    sendRequest(
        "sync", std::move(params),
        [cb = std::move(onOk)](const json::Value& res) {
            SyncResult out;
            if (auto* x = res.get("transferred")) out.transferred = x->asInt();
            if (auto* x = res.get("skipped")) out.skipped = x->asInt();
            if (auto* x = res.get("not_started")) out.notStarted = x->asInt();
            if (auto* x = res.get("recycled")) out.recycled = x->asInt();
            if (auto* x = res.get("kept_in_folder")) out.keptInFolder = x->asInt();
            if (auto* x = res.get("aborted")) out.aborted = x->asBool();
            if (auto* x = res.get("exit_code")) out.exitCode = x->asInt();
            if (auto* f = res.get("failed"); f && f->isArray()) {
                for (const auto& el : f->asArray()) {
                    FailedItem fi;
                    if (auto* p = el.get("path")) fi.path = p->asString();
                    if (auto* e = el.get("error")) fi.error = e->asString();
                    out.failed.push_back(std::move(fi));
                }
            }
            out.partial = parseStringArray(res.get("partial"));
            if (cb) cb(std::move(out));
        },
        std::move(onErr));
}

void EngineProcess::replyPrompt(int promptId, bool accept) {
    json::Object params;
    params["prompt_id"] = promptId;
    params["accept"]    = accept;
    sendRequest("prompt_reply", std::move(params), nullptr, nullptr);
}

void EngineProcess::abortSync() { sendRequest("abort", {}, nullptr, nullptr); }
// Refused if the sync has just finished, which its own result tells
void EngineProcess::pauseSync() { sendRequest("pause", {}, nullptr, nullptr); }
void EngineProcess::resumeSync() { sendRequest("resume", {}, nullptr, nullptr); }

} // namespace unison
