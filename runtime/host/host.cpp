// Enaga's host table for tests on a PC (tools/host_test.py builds it in; app builds never do): what an app's code
// reaches through enaga::host() when it runs without Enaga. <enaga/testing.hpp> declares the controls.
//
// What it does: log prints the line (and keeps it, testing::logged()); ms is a clock the test sets; fatal prints
// the reason and ends the run with exit status 3; midi_send keeps what was sent (testing::midi_sent()); the clock
// runs as the test (run_clock) or the app (clock_control) says, each clock_ticks call taking the next block's ticks,
// or the ticks the test placed (place_tick); the file and stream services answer as if no card were in
// (ENAGA_FILE_NO_CARD) until the test puts one in (insert_card, card_file): a card in memory, its asynchronous
// requests completing when the test says (run_files), with failures on demand (fail_card); the panel's lights, the speaker,
// the input and the menu do nothing; no computer records over USB (usb::outputs() is 0) until the test says one does
// (set_usb_outputs), and then what the app sends to each Out is kept, a block at a time (usb_sent, end_usb_block).
// The text drawing does nothing either: draw() can run, and the canvas's pixels are there to read, but text leaves
// none.
#include <enaga/app.hpp>
#include <enaga/testing.hpp>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace {

std::vector<std::string> g_logged;
std::vector<std::vector<uint8_t>> g_midi;
int32_t g_usb_outputs = 0;                                // what usb_outputs answers: 0 until set_usb_outputs
std::vector<float> g_usb_done[ENAGA_USB_OUTPUTS];         // each Out's ended blocks, interleaved stereo
std::vector<float> g_usb_block[ENAGA_USB_OUTPUTS];        // and this block's, while sends add to it
uint32_t g_usb_sent = 0;                                  // the Outs sent to this block: bit k for Out k + 1

// As Enaga's usb_audio_send: Out 1-8, ignored while nothing records; the block's first send to an Out sets it, later
// ones add to it.
void usb_send(uint32_t out, const float *stereo, uint32_t frames) {
    if (out - 1u >= ENAGA_USB_OUTPUTS || !g_usb_outputs || !stereo) return;
    std::vector<float> &block = g_usb_block[out - 1u];
    const uint32_t bit = 1u << (out - 1u);
    if (!(g_usb_sent & bit)) block.clear();
    if (block.size() < 2 * size_t(frames)) block.resize(2 * size_t(frames), 0.0f);
    for (size_t i = 0; i < 2 * size_t(frames); i++) block[i] += stereo[i];
    g_usb_sent |= bit;
}
uint32_t g_ms = 0;
enaga_clock_state_t g_clock = {0, 0, 120.0f, 0, 0.0f};
uint64_t g_frames = 0;                     // frames since run_clock
uint32_t g_from = 0, g_next = 0;           // the tick it started at, and the next to come
std::vector<enaga_clock_tick_t> g_placed;  // place_tick's, for the next clock_ticks call

// The next block's ticks: tick t falls (t - from) x frames-per-tick frames after the start, so nothing drifts.
uint32_t clock_ticks(enaga_clock_tick_t *ticks, uint32_t max) {
    if (!g_placed.empty()) {               // the test's own ticks, in place of the clock's
        uint32_t n = 0;
        for (const auto &tick : g_placed)
            if (n < max) ticks[n++] = tick;
        g_clock.position = g_placed.back().tick;
        g_clock.fraction = 0.0f;
        g_placed.clear();
        return n;
    }
    if (!g_clock.running) return 0;
    const double per_tick = 60.0 * ENAGA_SAMPLE_RATE / (double(g_clock.tempo) * ENAGA_CLOCK_PPQN);
    const uint64_t end = g_frames + ENAGA_BLOCK_FRAMES;
    uint32_t n = 0;
    for (double at; n < max && (at = double(g_next - g_from) * per_tick) < double(end); g_next++, n++) {
        ticks[n].tick = g_next;
        ticks[n].frame = at > double(g_frames) ? uint32_t(at - double(g_frames)) : 0;   // late (max was short): 0
    }
    g_frames = end;
    const double position = double(g_from) + double(g_frames) / per_tick;
    g_clock.position = uint32_t(position);
    g_clock.fraction = float(position - double(g_clock.position));
    return n;
}

// clock_control as the kernel's, for the INTERNAL source: START from 0, CONTINUE from the next tick, LOCATE, TEMPO
// (BPM x 100, 2000-30000). A change while running restarts the count at the next tick, which comes at once.
int32_t clock_control(uint32_t command, int32_t value) {
    switch (command) {
    case ENAGA_CLOCK_START: enaga::testing::run_clock(g_clock.tempo, 0); return 0;
    case ENAGA_CLOCK_STOP: g_clock.running = 0; return 0;
    case ENAGA_CLOCK_CONTINUE:
        if (!g_clock.running) enaga::testing::run_clock(g_clock.tempo, g_next);
        return 0;
    case ENAGA_CLOCK_LOCATE:
        if (value < 0) return -1;
        if (g_clock.running) enaga::testing::run_clock(g_clock.tempo, uint32_t(value));
        else g_next = g_clock.position = uint32_t(value), g_clock.fraction = 0.0f;
        return 0;
    case ENAGA_CLOCK_TEMPO:
        if (value < 2000 || value > 30000) return -1;
        if (g_clock.running) enaga::testing::run_clock(float(value) * 0.01f, g_next);
        else g_clock.tempo = float(value) * 0.01f;
        return 0;
    default: return -1;
    }
}


// ---- The card in memory ----
//
// Files by their path upper-cased (names compare without regard to case), with the path as given kept for listings;
// folders as a set. Writes are allowed where Enaga allows them: the data folder, /SAMPLES and /RECORD.

constexpr const char *kDataFolder = "/ENAGA/DATA/TEST";

struct CardFile {
    std::string path;                      // as created
    std::vector<uint8_t> bytes;
};
bool g_card = false;
int32_t g_fail = 0;                        // fail_card's error for every call, or 0
std::map<std::string, CardFile> g_files;
std::set<std::string> g_folders;           // upper case, without a trailing /

struct Open {
    bool used = false, write = false;
    std::string key;
    uint32_t position = 0;
    int pending = 0;
};
Open g_open[ENAGA_FILES_OPEN];

struct Request {
    enum Kind { read, write, load, list } kind;
    int32_t handle;
    void *buffer;
    const void *data;
    uint32_t bytes;
    std::string key, path;
    enaga_file_entry_t entry;
    enaga_file_done_t done;
    void *user;
    bool cancelled;
};
std::deque<Request> g_requests;

struct Stream {
    bool used = false, recording = false;
    std::string key, path;
    std::vector<uint8_t> data;             // playback: the file from the offset; recording: what was written
    uint32_t position = 0, underruns = 0, reserve = 0, ring = 0;
    uint32_t at = 0;                       // playback: the next byte of data
};
Stream g_streams[ENAGA_STREAMS];
bool g_starve = false;
uint32_t g_total_kib = 32u << 20;          // card_space(): a 32 GiB card, free what its files leave, until the test says
int64_t g_free_kib = -1;                   // the test's free space, or -1
bool g_counting = false;

std::string upper(std::string text) {
    for (char &c : text) c = char(c >= 'a' && c <= 'z' ? c - 32 : c);
    return text;
}
std::string parent(const std::string &key) { return key.substr(0, key.rfind('/')); }

int32_t check_path(const char *path) {
    if (!path || path[0] != '/' || std::strlen(path) > ENAGA_FILE_PATH_MAX) return ENAGA_FILE_BAD_PATH;
    std::string p(path);
    size_t start = 1;
    while (start <= p.size()) {
        size_t end = p.find('/', start);
        if (end == std::string::npos) end = p.size();
        std::string part = p.substr(start, end - start);
        if (part.empty() || part == "." || part == "..") return ENAGA_FILE_BAD_PATH;
        start = end + 1;
    }
    return ENAGA_FILE_OK;
}
int32_t usable(const char *path) {         // the card's state, then the path's form
    if (!g_card) return ENAGA_FILE_NO_CARD;
    if (g_fail) return g_fail;
    return check_path(path);
}
bool writable(const std::string &key) {
    for (const char *area : {kDataFolder, "/SAMPLES", "/RECORD"}) {
        std::string a = upper(area);
        if (key.compare(0, a.size(), a) == 0 && (key.size() == a.size() || key[a.size()] == '/')) return true;
    }
    return false;
}
void make_parents(const std::string &key) {
    for (size_t at = key.find('/', 1); at != std::string::npos; at = key.find('/', at + 1)) g_folders.insert(key.substr(0, at));
}
void put(const std::string &path, std::vector<uint8_t> bytes) {
    std::string key = upper(path);
    make_parents(key);
    g_files[key] = {path, std::move(bytes)};
}
bool is_folder(const std::string &key) {
    if (key.empty() || g_folders.count(key)) return true;
    for (const auto &[k, f] : g_files)
        if (k.compare(0, key.size() + 1, key + "/") == 0) return true;
    return false;
}
Open *handle(int32_t file) {
    if (file < 0 || file >= int32_t(ENAGA_FILES_OPEN) || !g_open[file].used) return nullptr;
    return &g_open[file];
}

int32_t file_open(const char *path, uint32_t mode) {
    if (int32_t r = usable(path)) return r;
    std::string key = upper(path);
    bool write = mode & ENAGA_FILE_WRITE;
    if (write && !writable(key)) return ENAGA_FILE_DENIED;
    if (!write && !g_files.count(key)) return ENAGA_FILE_NOT_FOUND;
    for (const Open &o : g_open)
        if (o.used && o.key == key && (o.write || write)) return ENAGA_FILE_BUSY;
    for (int32_t i = 0; i < int32_t(ENAGA_FILES_OPEN); i++)
        if (!g_open[i].used) {
            if (write) put(path, {});
            g_open[i] = {true, write, key, 0, 0};
            return i;
        }
    return ENAGA_FILE_TOO_MANY;
}
int32_t file_close(int32_t file) {
    Open *o = handle(file);
    if (!o) return ENAGA_FILE_BAD_HANDLE;
    for (Request &r : g_requests)
        if (r.handle == file && (r.kind == Request::read || r.kind == Request::write)) r.cancelled = true;
    *o = Open();
    return g_card ? ENAGA_FILE_OK : ENAGA_FILE_NO_CARD;
}
int32_t file_size(int32_t file) {
    Open *o = handle(file);
    if (!o) return ENAGA_FILE_BAD_HANDLE;
    if (!g_card) return ENAGA_FILE_NO_CARD;
    if (g_fail) return g_fail;
    auto it = g_files.find(o->key);
    return it == g_files.end() ? ENAGA_FILE_NOT_FOUND : int32_t(it->second.bytes.size());
}
int32_t file_seek(int32_t file, uint32_t position) {
    Open *o = handle(file);
    if (!o) return ENAGA_FILE_BAD_HANDLE;
    if (o->pending) return ENAGA_FILE_BUSY;
    if (!g_card) return ENAGA_FILE_NO_CARD;
    o->position = position;
    return ENAGA_FILE_OK;
}
void fill_info(enaga_file_info_t *info, const std::string &name, uint32_t size, bool folder) {
    std::memset(info, 0, sizeof *info);
    std::strncpy(info->name, name.c_str(), sizeof info->name - 1);
    info->size = size;
    info->flags = folder ? ENAGA_FILE_FOLDER : 0;
}
int32_t file_info(const char *path, enaga_file_info_t *info) {
    if (int32_t r = usable(path)) return r;
    std::string key = upper(path), name = std::string(path).substr(std::string(path).rfind('/') + 1);
    auto it = g_files.find(key);
    if (it != g_files.end()) {
        fill_info(info, it->second.path.substr(it->second.path.rfind('/') + 1), uint32_t(it->second.bytes.size()), false);
        return ENAGA_FILE_OK;
    }
    if (!is_folder(key)) return ENAGA_FILE_NOT_FOUND;
    fill_info(info, name, 0, true);
    return ENAGA_FILE_OK;
}
int32_t file_remove(const char *path) {
    if (int32_t r = usable(path)) return r;
    std::string key = upper(path);
    if (!writable(key)) return ENAGA_FILE_DENIED;
    for (const Open &o : g_open)
        if (o.used && o.key == key) return ENAGA_FILE_BUSY;
    if (g_files.erase(key)) return ENAGA_FILE_OK;
    if (!is_folder(key)) return ENAGA_FILE_NOT_FOUND;
    for (const auto &[k, f] : g_files)
        if (k.compare(0, key.size() + 1, key + "/") == 0) return ENAGA_FILE_DENIED;   // not empty
    for (const auto &f : g_folders)
        if (f.compare(0, key.size() + 1, key + "/") == 0) return ENAGA_FILE_DENIED;
    g_folders.erase(key);
    return ENAGA_FILE_OK;
}
bool within(const std::string &key, const std::string &folder) { return key.compare(0, folder.size() + 1, folder + "/") == 0; }
int32_t file_rename(const char *from, const char *to) {
    if (int32_t r = usable(from)) return r;
    if (int32_t r = usable(to)) return r;
    const std::string key = upper(from), target = upper(to);
    if (!writable(key) || !writable(target)) return ENAGA_FILE_DENIED;
    const bool file = g_files.count(key) != 0;
    if (!file && !is_folder(key)) return ENAGA_FILE_NOT_FOUND;
    if (!file && within(target, key)) return ENAGA_FILE_BAD_PATH;
    for (const Open &o : g_open)
        if (o.used && o.key == key) return ENAGA_FILE_BUSY;
    if (target != key && (g_files.count(target) || is_folder(target))) return ENAGA_FILE_EXISTS;
    if (file) {
        std::vector<uint8_t> bytes = std::move(g_files[key].bytes);
        g_files.erase(key);
        put(to, std::move(bytes));
        return ENAGA_FILE_OK;
    }
    const std::map<std::string, CardFile> files = std::move(g_files);
    const std::set<std::string> folders = std::move(g_folders);
    g_files.clear();
    g_folders.clear();
    for (const auto &[k, f] : files)
        put(within(k, key) ? to + f.path.substr(key.size()) : f.path, f.bytes);
    for (const std::string &f : folders)
        g_folders.insert(f == key || within(f, key) ? target + f.substr(key.size()) : f);
    make_parents(target + "/");
    for (Open &o : g_open)
        if (o.used && within(o.key, key)) o.key = target + o.key.substr(key.size());
    return ENAGA_FILE_OK;
}
int32_t file_make_folder(const char *path) {
    if (int32_t r = usable(path)) return r;
    std::string key = upper(path);
    if (!writable(key)) return ENAGA_FILE_DENIED;
    if (g_files.count(key)) return ENAGA_FILE_EXISTS;
    make_parents(key + "/");
    return ENAGA_FILE_OK;
}
int32_t file_read_all(const char *path, void *buffer, uint32_t max) {
    if (int32_t r = usable(path)) return r;
    auto it = g_files.find(upper(path));
    if (it == g_files.end()) it = g_files.find(upper(path) + ".TMP");   // a save cut short
    if (it == g_files.end()) return ENAGA_FILE_NOT_FOUND;
    if (it->second.bytes.size() > max) return ENAGA_FILE_TOO_BIG;
    std::memcpy(buffer, it->second.bytes.data(), it->second.bytes.size());
    return int32_t(it->second.bytes.size());
}
int32_t file_save(const char *path, const void *data, uint32_t bytes) {
    if (int32_t r = usable(path)) return r;
    if (!writable(upper(path))) return ENAGA_FILE_DENIED;
    const uint8_t *p = static_cast<const uint8_t *>(data);
    put(path, std::vector<uint8_t>(p, p + bytes));
    return ENAGA_FILE_OK;
}

int32_t queue(Request request) {
    if (!g_card) return ENAGA_FILE_NO_CARD;
    if (g_fail) return g_fail;
    if (request.handle >= 0) handle(request.handle)->pending++;
    g_requests.push_back(std::move(request));
    return ENAGA_FILE_OK;
}
int32_t file_read(int32_t file, void *buffer, uint32_t bytes, enaga_file_done_t done, void *user) {
    Open *o = handle(file);
    if (!o) return ENAGA_FILE_BAD_HANDLE;
    return queue({Request::read, file, buffer, nullptr, bytes, o->key, {}, nullptr, done, user, false});
}
int32_t file_write(int32_t file, const void *data, uint32_t bytes, enaga_file_done_t done, void *user) {
    Open *o = handle(file);
    if (!o) return ENAGA_FILE_BAD_HANDLE;
    if (!o->write) return ENAGA_FILE_DENIED;
    return queue({Request::write, file, nullptr, data, bytes, o->key, {}, nullptr, done, user, false});
}
int32_t file_load(const char *path, void *buffer, uint32_t max, enaga_file_done_t done, void *user) {
    if (int32_t r = usable(path)) return r;
    return queue({Request::load, -1, buffer, nullptr, max, upper(path), path, nullptr, done, user, false});
}
int32_t file_list(const char *path, enaga_file_entry_t entry, enaga_file_done_t done, void *user) {
    if (int32_t r = usable(path)) return r;
    std::string key = upper(path);
    if (key == "/") key.clear();
    return queue({Request::list, -1, nullptr, nullptr, 0, key, path, entry, done, user, false});
}

int32_t run(Request &r) {                  // one request's result
    if (r.cancelled) return ENAGA_FILE_CANCELLED;
    if (!g_card) return ENAGA_FILE_NO_CARD;
    if (g_fail) return g_fail;
    auto it = g_files.find(r.key);
    switch (r.kind) {
    case Request::read: {
        Open *o = handle(r.handle);
        if (it == g_files.end()) return ENAGA_FILE_NOT_FOUND;
        const auto &bytes = it->second.bytes;
        uint32_t n = o->position >= bytes.size() ? 0 : uint32_t(std::min<size_t>(r.bytes, bytes.size() - o->position));
        std::memcpy(r.buffer, bytes.data() + o->position, n);
        o->position += n;
        return int32_t(n);
    }
    case Request::write: {
        Open *o = handle(r.handle);
        auto &bytes = g_files[r.key].bytes;
        if (bytes.size() < o->position + r.bytes) bytes.resize(o->position + r.bytes);
        std::memcpy(bytes.data() + o->position, r.data, r.bytes);
        o->position += r.bytes;
        return int32_t(r.bytes);
    }
    case Request::load:
        if (it == g_files.end()) return ENAGA_FILE_NOT_FOUND;
        if (it->second.bytes.size() > r.bytes) return ENAGA_FILE_TOO_BIG;
        std::memcpy(r.buffer, it->second.bytes.data(), it->second.bytes.size());
        return int32_t(it->second.bytes.size());
    case Request::list: {
        if (!is_folder(r.key)) return ENAGA_FILE_NOT_FOUND;
        std::map<std::string, std::pair<std::string, int64_t>> entries;   // upper name: (name, size or -1)
        for (const auto &[k, f] : g_files)
            if (parent(k) == r.key) entries[k] = {f.path.substr(f.path.rfind('/') + 1), int64_t(f.bytes.size())};
        for (const auto &f : g_folders)
            if (parent(f) == r.key) entries[f] = {f.substr(f.rfind('/') + 1), -1};
        for (const auto &[k, e] : entries)
            if (k != r.key) {
                enaga_file_info_t info;
                fill_info(&info, e.first, e.second < 0 ? 0 : uint32_t(e.second), e.second < 0);
                r.entry(r.user, &info);
            }
        return int32_t(entries.size());
    }
    }
    return ENAGA_FILE_CARD_ERROR;
}

int32_t stream_open(const char *path, uint32_t offset, void *, uint32_t ring_bytes) {
    if (int32_t r = usable(path)) return r;
    if (ring_bytes < ENAGA_STREAM_RING_MIN || (ring_bytes & (ring_bytes - 1))) return ENAGA_FILE_TOO_BIG;
    auto it = g_files.find(upper(path));
    if (it == g_files.end()) return ENAGA_FILE_NOT_FOUND;
    for (int32_t i = 0; i < int32_t(ENAGA_STREAMS); i++)
        if (!g_streams[i].used) {
            const auto &bytes = it->second.bytes;
            g_streams[i] = Stream();
            g_streams[i].used = true;
            g_streams[i].key = it->first;
            g_streams[i].ring = ring_bytes;
            if (offset < bytes.size()) g_streams[i].data.assign(bytes.begin() + offset, bytes.end());
            return i;
        }
    return ENAGA_FILE_TOO_MANY;
}
int32_t stream_create(const char *path, uint32_t reserve, void *, uint32_t ring_bytes) {
    if (int32_t r = usable(path)) return r;
    if (!writable(upper(path))) return ENAGA_FILE_DENIED;
    if (ring_bytes < ENAGA_STREAM_RING_MIN || (ring_bytes & (ring_bytes - 1))) return ENAGA_FILE_TOO_BIG;
    for (int32_t i = 0; i < int32_t(ENAGA_STREAMS); i++)
        if (!g_streams[i].used) {
            g_streams[i] = Stream();
            g_streams[i].used = g_streams[i].recording = true;
            g_streams[i].path = path;
            g_streams[i].reserve = reserve;
            g_streams[i].ring = ring_bytes;
            g_streams[i].data.assign(reserve, 0);
            put(path, {});
            return i;
        }
    return ENAGA_FILE_TOO_MANY;
}
Stream *stream(int32_t s) {
    if (s < 0 || s >= int32_t(ENAGA_STREAMS) || !g_streams[s].used) return nullptr;
    return &g_streams[s];
}
uint32_t stream_read(int32_t s, void *out, uint32_t bytes) {
    Stream *st = stream(s);
    if (!st || st->recording || !g_card || g_fail) return 0;
    uint32_t left = uint32_t(st->data.size()) - st->at, n = std::min(bytes, left);
    if (g_starve && n) {                   // the card too slow: the ring ran dry
        st->underruns++;
        return 0;
    }
    std::memcpy(out, st->data.data() + st->at, n);
    st->at += n;
    st->position += n;
    return n;
}
uint32_t stream_write(int32_t s, const void *data, uint32_t bytes) {
    Stream *st = stream(s);
    if (!st || !st->recording || !g_card || g_fail) return 0;
    if (g_starve) {
        st->underruns++;
        return 0;
    }
    const uint8_t *p = static_cast<const uint8_t *>(data);
    st->data.insert(st->data.end(), p, p + bytes);
    st->position += bytes;
    return bytes;
}
int32_t stream_status(int32_t s, enaga_stream_status_t *status) {
    Stream *st = stream(s);
    if (!st) return ENAGA_FILE_BAD_HANDLE;
    *status = {};
    status->position = st->position;
    status->underruns = st->underruns;
    if (!g_card) status->state = ENAGA_FILE_NO_CARD;
    else if (g_fail) status->state = g_fail;
    else if (st->recording) status->state = ENAGA_STREAM_RUNNING;
    else {
        uint32_t left = uint32_t(st->data.size()) - st->at;
        status->buffered = std::min(left, st->ring);
        status->state = left ? ENAGA_STREAM_RUNNING : ENAGA_STREAM_ENDED;
    }
    return ENAGA_FILE_OK;
}
int32_t card_space(uint32_t *free_kib, uint32_t *total_kib) {
    if (!g_card) return ENAGA_FILE_NO_CARD;
    if (g_fail && g_fail != ENAGA_FILE_FULL) return g_fail;
    if (g_counting) return ENAGA_FILE_BUSY;
    uint64_t used = 0;
    for (const auto &[k, f] : g_files) used += (f.bytes.size() + 1023) / 1024;
    const uint32_t free = g_free_kib >= 0 ? uint32_t(g_free_kib) : g_fail ? 0 : used >= g_total_kib ? 0 : uint32_t(g_total_kib - used);
    if (free_kib) *free_kib = free;
    if (total_kib) *total_kib = g_total_kib;
    return ENAGA_FILE_OK;
}

int32_t stream_seek(int32_t s, uint32_t offset) {   // the card is instant here: the ring is full again at once
    Stream *st = stream(s);
    if (!st || st->recording) return ENAGA_FILE_BAD_HANDLE;
    if (!g_card) return ENAGA_FILE_NO_CARD;
    if (g_fail) return g_fail;
    auto it = g_files.find(st->key);
    if (it == g_files.end()) return ENAGA_FILE_NOT_FOUND;
    const auto &bytes = it->second.bytes;
    st->data.assign(bytes.begin() + std::min<size_t>(offset, bytes.size()), bytes.end());
    st->at = 0;
    return ENAGA_FILE_OK;
}
int32_t stream_close(int32_t s, const void *header, uint32_t header_bytes) {
    Stream *st = stream(s);
    if (!st) return ENAGA_FILE_BAD_HANDLE;
    int32_t result = !g_card ? ENAGA_FILE_NO_CARD : g_fail ? g_fail : ENAGA_FILE_OK;
    if (st->recording && result == ENAGA_FILE_OK) {
        if (header && header_bytes) {
            if (st->data.size() < header_bytes) st->data.resize(header_bytes);
            std::memcpy(st->data.data(), header, header_bytes);
        }
        put(st->path, st->data);
    }
    *st = Stream();
    return result;
}

enaga_host_t make() {
    enaga_host_t h{};
    h.abi_version = ENAGA_ABI_VERSION;
    h.size = sizeof h;
    h.log = [](const char *text) {
        g_logged.emplace_back(text);
        std::printf("log: %s\n", text);
    };
    h.ms = [] { return g_ms; };
    h.fatal = [](const char *reason) {
        std::printf("fatal: %s\n", reason);
        std::fflush(stdout);
        std::exit(3);
    };
    h.sample_rate = ENAGA_SAMPLE_RATE;
    h.block_frames = ENAGA_BLOCK_FRAMES;
    h.text = [](uint8_t *, int, int, const char *, uint8_t) {};
    h.text_scaled = [](uint8_t *, int, int, const char *, uint8_t, uint32_t) {};
    h.frame_rate = [](uint32_t fps) { return int32_t(fps >= ENAGA_FRAME_RATE && fps <= ENAGA_FRAME_RATE_MAX ? 0 : -1); };
    h.audio_load = [] { return 0u; };
    h.audio_load_peak = [] { return 0u; };
    h.audio_load_average = [] { return 0u; };
    h.audio_load_max = [](int32_t) { return 0u; };
    h.audio_overruns = [] { return 0u; };
    h.led = [](uint32_t, uint32_t, uint32_t, uint32_t) {};
    h.file_open = file_open;
    h.file_close = file_close;
    h.file_size = file_size;
    h.file_seek = file_seek;
    h.file_info = file_info;
    h.file_remove = file_remove;
    h.file_rename = file_rename;
    h.file_make_folder = file_make_folder;
    h.file_read_all = file_read_all;
    h.file_save = file_save;
    h.file_read = file_read;
    h.file_write = file_write;
    h.file_load = file_load;
    h.file_list = file_list;
    h.file_data_folder = [] { return kDataFolder; };
    h.stream_open = stream_open;
    h.stream_create = stream_create;
    h.stream_read = stream_read;
    h.stream_write = stream_write;
    h.stream_status = stream_status;
    h.stream_close = stream_close;
    h.stream_seek = stream_seek;
    h.card_space = card_space;
    h.open_menu = [] {};
    h.set_busy = [](uint32_t) {};
    h.speaker = [](uint32_t) {};
    h.headphones = [] { return int32_t(0); };
    h.device = [] { return uint32_t(ENAGA_DEVICE_SMPLTREK); };
    h.input = [](uint32_t, uint32_t) { return int32_t(0); };
    h.input_gain = [](uint32_t half_db) { return int32_t(half_db <= 119 ? 0 : -1); };
    h.midi_send = [](uint32_t, const uint8_t *data, uint32_t bytes) {
        g_midi.emplace_back(data, data + bytes);
        return int32_t(0);
    };
    h.midi_channel = [] { return 0u; };
    h.clock_control = clock_control;
    h.clock_state = [](enaga_clock_state_t *state) { *state = g_clock; };
    h.clock_ticks = clock_ticks;
    h.battery = [] { return int32_t(-1); };
    h.usb_send = usb_send;
    h.usb_outputs = [] { return g_usb_outputs; };
    h.worker_start = [](void (*job)(void *), void *user) {   // on a PC the job runs to its end here
        if (!job) return int32_t(-1);
        job(user);
        return int32_t(0);
    };
    h.worker_yield = [] { return int32_t(1); };
    h.worker_running = [] { return int32_t(0); };
    h.copy_start = [](void *dst, const void *src, uint32_t bytes) {   // on a PC the copy is done before it returns
        static int32_t copies;
        const auto d = reinterpret_cast<uintptr_t>(dst), s = reinterpret_cast<uintptr_t>(src);
        if (bytes && d < s + bytes && s < d + bytes) return int32_t(-1);
        std::memcpy(dst, src, bytes);
        return copies++ & 0x7FFFFFFF;
    };
    h.copy_done = [](int32_t copy) { return int32_t(copy >= 0); };
    return h;
}

enaga_host_t g_host = make();

}  // namespace

namespace enaga {
const enaga_host_t &host() { return g_host; }
[[noreturn]] void fatal(const char *reason) {
    g_host.fatal(reason);
    std::exit(3);
}

namespace testing {
enaga_host_t &host_table() { return g_host; }        // for web.cpp, to fill in what a page has
const std::vector<std::string> &logged() { return g_logged; }
const std::vector<std::vector<uint8_t>> &midi_sent() { return g_midi; }
void clear_host() {
    g_logged.clear();
    g_midi.clear();
    for (auto &out : g_usb_done) out.clear();
    g_usb_sent = 0;
}
void set_usb_outputs(int outputs) { g_usb_outputs = int32_t(outputs); }
void end_usb_block(uint32_t frames) {
    for (uint32_t k = 0; g_usb_outputs && k < ENAGA_USB_OUTPUTS; k++) {
        std::vector<float> &block = g_usb_block[k];
        if (!(g_usb_sent & (1u << k))) block.clear();     // an Out nobody sent to is silent
        block.resize(2 * size_t(frames), 0.0f);           // a short send padded with silence, a long one cut
        g_usb_done[k].insert(g_usb_done[k].end(), block.begin(), block.end());
    }
    g_usb_sent = 0;
}
std::vector<float> usb_sent(int out) {
    if (out < 1 || out > int(ENAGA_USB_OUTPUTS)) return {};
    std::vector<float> sent = g_usb_done[out - 1];
    if (g_usb_sent & (1u << (out - 1)))
        sent.insert(sent.end(), g_usb_block[out - 1].begin(), g_usb_block[out - 1].end());
    return sent;
}
void set_ms(uint32_t ms) { g_ms = ms; }
void run_clock(float bpm, uint32_t from_tick) {
    g_clock.running = 1;
    g_clock.tempo = bpm;
    g_frames = 0;
    g_from = g_next = from_tick;
    g_clock.position = from_tick;
    g_clock.fraction = 0.0f;
}
void stop_clock() { g_clock.running = 0; }
void place_tick(uint32_t tick, uint32_t frame) {
    g_placed.push_back({tick, frame < ENAGA_BLOCK_FRAMES ? frame : ENAGA_BLOCK_FRAMES - 1});
}

void insert_card() { g_card = true; }
void remove_card() {
    g_card = false;
    for (Open &o : g_open) o = Open();           // handles opened before are dead
}
void erase_card() {
    g_files.clear();
    g_folders.clear();
}
void card_file(const std::string &path, const std::vector<uint8_t> &bytes) {
    g_card = true;
    put(path, bytes);
}
std::optional<std::vector<uint8_t>> card_contents(const std::string &path) {
    auto it = g_files.find(upper(path));
    if (it == g_files.end()) return std::nullopt;
    return it->second.bytes;
}
std::vector<std::string> card_paths() {
    std::vector<std::string> out;
    for (const auto &[k, f] : g_files) out.push_back(f.path);
    return out;
}
void fail_card(int32_t error) { g_fail = error < 0 ? error : 0; }
void starve_streams(bool starve) { g_starve = starve; }
void card_size(uint32_t total_kib) { g_total_kib = total_kib; }
void card_free(int64_t free_kib) { g_free_kib = free_kib; }
void card_counting(bool counting) { g_counting = counting; }
size_t pending_files() { return g_requests.size(); }
size_t run_files(size_t max) {
    size_t done = 0;
    while (done < max && !g_requests.empty()) {   // requests made by the callbacks run too, in order
        Request r = std::move(g_requests.front());
        g_requests.pop_front();
        int32_t result = run(r);
        if (!r.cancelled && r.handle >= 0 && handle(r.handle)) handle(r.handle)->pending--;   // a cancelled one's
                                                 // handle may be another file's now (as files.c finish())
        if (r.done) r.done(r.user, result);
        done++;
    }
    return done;
}
}  // namespace testing
}  // namespace enaga
