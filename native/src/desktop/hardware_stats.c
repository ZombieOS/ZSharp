/* On-demand system counters. Each window group shares its previous samples,
 * with independent locks so a slow GPU provider cannot stall a memory read. */
#define _CRT_SECURE_NO_WARNINGS
#if defined(__linux__)
#define _POSIX_C_SOURCE 200809L
#endif
#include "hardware_stats.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <wchar.h>
#else
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include <net/if.h>
#ifdef __APPLE__
#include <mach/mach.h>
#include <sys/sysctl.h>
#include <sys/socket.h>
#include <net/route.h>
#endif
#endif

enum Counter { CPU, MEMORY, NETWORK, GPU, KEYBOARD, COUNTER_COUNT };

typedef struct {
#ifdef _WIN32
    SRWLOCK lock;
#else
    pthread_mutex_t lock;
#endif
    uint64_t due;
    char values[2][32];
} Sample;

typedef struct { uint64_t idle, total; } CpuTimes;
typedef struct { uint64_t id, received, sent; } Interface;
typedef struct {
    Interface *rows;
    size_t count;
    uint64_t time;
} Traffic;

#ifdef _WIN32
#if defined(_WIN64) && (defined(_M_X64) || defined(__x86_64__))
/* The x64 d3dkmthk.h layout is fixed by the Windows SDK. MinGW omits
 * these declarations. Keep the optional fast path confined to this ABI
 * and fall back to public PDH counters on other platforms or driver errors. */
#define ZSHARP_GPU_NODE_SAMPLING 1
typedef struct { ULONG handle; LUID luid; ULONG sources; BOOL precise; } AdapterInfo;
typedef struct { ULONG count; AdapterInfo *items; } AdapterList;
typedef struct {
    ULONG type;
    LUID luid;
    HANDLE process;
    union {
        struct { ULONG segments, nodes; } adapter;
        int64_t running;
        unsigned char storage[776];
    } result;
    ULONG node;
} NodeQuery;
static_assert(sizeof(AdapterList) == 16 && sizeof(AdapterInfo) == 20);
static_assert(sizeof(NodeQuery) == 808 && offsetof(NodeQuery, result) == 24 &&
              offsetof(NodeQuery, node) == 800);
typedef struct { LUID luid; ULONG id; int64_t ticks; } GpuNode;
typedef struct {
    LONG (WINAPI *query)(NodeQuery *);
    HMODULE library;
    GpuNode *nodes;
    size_t count;
    uint64_t previous, refresh;
} NodeSampler;
#endif

typedef struct {
    HMODULE library;
    typeof(&PdhOpenQueryW) open;
    typeof(&PdhCloseQuery) close;
    typeof(&PdhCollectQueryData) collect;
    typeof(&PdhAddEnglishCounterW) add;
    typeof(&PdhGetFormattedCounterArrayW) read;
    PDH_HQUERY query;
    PDH_HCOUNTER counter;
    PDH_FMT_COUNTERVALUE_ITEM_W *items;
    DWORD capacity;
#ifdef ZSHARP_GPU_NODE_SAMPLING
    NodeSampler engines;
#endif
} Gpu;
#endif

struct ZSharpHardwareStats {
    Sample samples[COUNTER_COUNT];
    CpuTimes cpu;
    Traffic traffic;
#ifdef _WIN32
    HMODULE ip_helper;
    Gpu gpu;
#endif
};

static uint64_t now_ms(void) {
#ifdef _WIN32
    LARGE_INTEGER ticks, hz;
    if (!QueryPerformanceCounter(&ticks) || !QueryPerformanceFrequency(&hz)) return GetTickCount64();
    return (uint64_t)((double)ticks.QuadPart * 1000.0 / (double)hz.QuadPart);
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) return 0;
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000;
#endif
}

#ifdef _WIN32
static uint64_t ticks(FILETIME t) {
    return ((uint64_t)t.dwHighDateTime << 32) | t.dwLowDateTime;
}

static int cpu_times(CpuTimes *times) {
    FILETIME idle, kernel, user;
    if (!GetSystemTimes(&idle, &kernel, &user)) return 0;
    *times = (CpuTimes){ticks(idle), ticks(kernel) + ticks(user)};
    return 1;
}

static int memory_bytes(uint64_t *total, uint64_t *available) {
    MEMORYSTATUSEX status = {.dwLength = sizeof(status)};
    if (!GlobalMemoryStatusEx(&status)) return 0;
    *total = status.ullTotalPhys;
    *available = status.ullAvailPhys;
    return 1;
}

static int active_adapter(const MIB_IF_ROW2 *row) {
    return row->OperStatus == IfOperStatusUp && row->Type != IF_TYPE_SOFTWARE_LOOPBACK &&
        row->Type != IF_TYPE_TUNNEL && !row->InterfaceAndOperStatusFlags.FilterInterface;
}

static int traffic_read(ZSharpHardwareStats *stats, Traffic *next) {
    if (!stats->ip_helper)
        stats->ip_helper = LoadLibraryExW(L"iphlpapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!stats->ip_helper) return 0;
    typeof(&GetIfTable2) read_table = (typeof(read_table))GetProcAddress(stats->ip_helper, "GetIfTable2");
    typeof(&FreeMibTable) release = (typeof(release))GetProcAddress(stats->ip_helper, "FreeMibTable");
    PMIB_IF_TABLE2 table = NULL;
    if (!read_table || !release || read_table(&table) != NO_ERROR || !table) return 0;
    /* Prefer physical interfaces to avoid double counting a VPN or virtual
     * switch. Guests may have only virtual adapters. */
    int physical = 0;
    for (ULONG i = 0; i < table->NumEntries; ++i) {
        const MIB_IF_ROW2 *row = &table->Table[i];
        if (active_adapter(row) && row->InterfaceAndOperStatusFlags.HardwareInterface) physical = 1;
    }
    next->rows = calloc(table->NumEntries, sizeof(Interface));
    if (next->rows) {
        for (ULONG i = 0; i < table->NumEntries; ++i) {
            const MIB_IF_ROW2 *row = &table->Table[i];
            if (!active_adapter(row) ||
                (physical && !row->InterfaceAndOperStatusFlags.HardwareInterface)) continue;
            next->rows[next->count++] = (Interface){row->InterfaceLuid.Value, row->InOctets, row->OutOctets};
        }
    }
    release(table);
    return next->count > 0;
}

static void keyboard_sample(Sample *s) {
    HWND foreground = GetForegroundWindow();
    DWORD thread = foreground ? GetWindowThreadProcessId(foreground, NULL) : 0;
    if (!thread) return;
    LANGID lang = LOWORD((ULONG_PTR)GetKeyboardLayout(thread));
    if (!lang) return;
    WCHAR label[16];
    int n = GetLocaleInfoW(lang, LOCALE_SISO639LANGNAME2, label, ARRAYSIZE(label));
    if (n <= 1) n = GetLocaleInfoW(lang, LOCALE_SISO639LANGNAME, label, ARRAYSIZE(label));
    if (n <= 1) return;
    for (int i = 0; i < n - 1; ++i) {
        WCHAR c = label[i];
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
        if (c < 'A' || c > 'Z') { s->values[0][0] = 0; return; }
        s->values[0][i] = (char)c;
    }
    s->values[0][n - 1] = 0;
}

#ifdef ZSHARP_GPU_NODE_SAMPLING
static void engines_close(NodeSampler *s) {
    free(s->nodes);
    if (s->library) FreeLibrary(s->library);
    *s = (NodeSampler){0};
}

static int engine_ticks(NodeSampler *s, LUID luid, ULONG id, int64_t *ticks) {
    NodeQuery query = {.type = 5, .luid = luid, .node = id}; /* D3DKMT_QUERYSTATISTICS_NODE */
    if (s->query(&query) != 0) return 0;
    *ticks = query.result.running;
    return 1;
}

static int engines_open(NodeSampler *s) {
    s->library = LoadLibraryExW(L"gdi32.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!s->library) return 0;
    LONG (WINAPI *enumerate)(AdapterList *) =
        (typeof(enumerate))GetProcAddress(s->library, "D3DKMTEnumAdapters2");
    LONG (WINAPI *release)(const ULONG *) =
        (typeof(release))GetProcAddress(s->library, "D3DKMTCloseAdapter");
    s->query = (typeof(s->query))GetProcAddress(s->library, "D3DKMTQueryStatistics");
    if (!enumerate || !release || !s->query) goto fail;
    AdapterList adapters = {0};
    /* The sizing call reports the system maximum (e.g. 34 even with
     * three adapters), not the number of GPUs currently connected. */
    AdapterInfo items[256] = {0};
    if (enumerate(&adapters) != 0 || !adapters.count || adapters.count > ARRAYSIZE(items)) goto fail;
    adapters.items = items;
    if (enumerate(&adapters) != 0) goto fail;
    /* Enumeration opens handles. All queries below use LUIDs only. */
    for (size_t i = 0; i < ARRAYSIZE(items); ++i)
        if (items[i].handle) release(&items[i].handle);
    for (size_t i = 0; i < ARRAYSIZE(items); ++i) {
        if (!items[i].handle) continue;
        NodeQuery q = {.type = 0, .luid = items[i].luid}; /* D3DKMT_QUERYSTATISTICS_ADAPTER */
        if (s->query(&q) != 0 || !q.result.adapter.nodes || q.result.adapter.nodes > 256) continue;
        GpuNode *nodes = realloc(s->nodes, (s->count + q.result.adapter.nodes) * sizeof(*nodes));
        if (!nodes) goto fail;
        s->nodes = nodes;
        for (ULONG id = 0; id < q.result.adapter.nodes; ++id) {
            int64_t ticks;
            if (engine_ticks(s, q.luid, id, &ticks))
                s->nodes[s->count++] = (GpuNode){q.luid, id, ticks};
        }
    }
    if (!s->count) goto fail;
    s->previous = now_ms();
    s->refresh = s->previous + 60000;
    return 1;
fail:
    engines_close(s);
    return 0;
}

static int engine_utilization(uint64_t peak, uint64_t elapsed_ms) {
    double percent = (double)peak / (elapsed_ms * 100.0);
    return percent >= 100 ? 100 : (int)(percent + 0.5);
}

static int engines_read(NodeSampler *s, Sample *sample) {
    uint64_t peak = 0;
    for (size_t i = 0; i < s->count; i++) {
        GpuNode *node = &s->nodes[i];
        int64_t current;
        if (!engine_ticks(s, node->luid, node->id, &current)) return 0;
        /* Some drivers start at a negative offset. Skip a reset and use
         * unsigned subtraction to avoid overflow across a sign change. */
        if (current >= node->ticks) {
            uint64_t delta = (uint64_t)current - (uint64_t)node->ticks;
            if (delta > peak) peak = delta;
        }
        node->ticks = current;
    }
    uint64_t now = now_ms();
    if (now <= s->previous) return 0;
    snprintf(sample->values[0], sizeof(sample->values[0]), "%d",
             engine_utilization(peak, now - s->previous));
    s->previous = now;
    if (now >= s->refresh) {
        engines_close(s);
        engines_open(s);
    }
    return 1;
}
#endif

static void gpu_close(Gpu *g) {
#ifdef ZSHARP_GPU_NODE_SAMPLING
    engines_close(&g->engines);
#endif
    if (g->query) g->close(g->query);
    free(g->items);
    if (g->library) FreeLibrary(g->library);
    *g = (Gpu){0};
}

static int gpu_open(Gpu *g) {
    g->library = LoadLibraryExW(L"pdh.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!g->library) return 0;
#define RESOLVE(member, name) do { \
    g->member = (typeof(g->member))GetProcAddress(g->library, #name); \
    if (!g->member) return 0; \
} while (0)
    RESOLVE(open, PdhOpenQueryW);
    RESOLVE(close, PdhCloseQuery);
    RESOLVE(collect, PdhCollectQueryData);
    RESOLVE(add, PdhAddEnglishCounterW);
    RESOLVE(read, PdhGetFormattedCounterArrayW);
#undef RESOLVE
    return g->open(NULL, 0, &g->query) == ERROR_SUCCESS &&
           g->add(g->query, L"\\GPU Engine(*)\\Utilization Percentage", 0, &g->counter) == ERROR_SUCCESS &&
           g->collect(g->query) == ERROR_SUCCESS;
}

/* PDH names contain pid_N_luid_..._phys_N_eng_N_engtype_TYPE[#N].
 * Group active processes by adapter and engine, ignoring instance suffixes.
 * Compact into the already-consumed part of the transient PDH result array. */
static int busiest_engine(PDH_FMT_COUNTERVALUE_ITEM_W *items, DWORD count, int *result) {
    DWORD engines = 0;
    double peak = 0;
    int available = 0;
    for (DWORD i = 0; i < count; ++i) {
        const PDH_FMT_COUNTERVALUE *value = &items[i].FmtValue;
        if (!items[i].szName || (value->CStatus != PDH_CSTATUS_VALID_DATA &&
                                 value->CStatus != PDH_CSTATUS_NEW_DATA) ||
            !isfinite(value->doubleValue) || value->doubleValue < 0) continue;
        WCHAR *key = wcsstr(items[i].szName, L"_luid_");
        if (!key || !wcsstr(key, L"_eng_")) continue;
        WCHAR *suffix = wcschr(key, L'#');
        if (suffix) *suffix = 0;
        available = 1;
        double load = value->doubleValue;
        if (!load) continue;
        DWORD engine = 0;
        while (engine < engines && wcscmp(key, items[engine].szName)) ++engine;
        if (engine == engines) {
            items[engine].szName = key;
            items[engine].FmtValue.doubleValue = 0;
            ++engines;
        }
        double sum = (items[engine].FmtValue.doubleValue += load);
        if (sum > peak) peak = sum;
    }
    if (available) *result = peak < 100 ? (int)(peak + 0.5) : 100;
    return available;
}

static void gpu_sample(Gpu *g, Sample *s) {
    if (!g->query) {
#ifdef ZSHARP_GPU_NODE_SAMPLING
        if (g->engines.count) {
            if (engines_read(&g->engines, s)) return;
            engines_close(&g->engines);
        }
        if (engines_open(&g->engines)) return;
#endif
        if (!gpu_open(g)) goto failed;
        return; /* Utilization needs two snapshots. */
    }
    if (g->collect(g->query) != ERROR_SUCCESS) goto failed;
    for (int attempt = 0; attempt < 3; ++attempt) {
        DWORD size = g->capacity, count = 0;
        DWORD rc = (DWORD)g->read(g->counter, PDH_FMT_DOUBLE, &size, &count, g->items);
        if (rc == ERROR_SUCCESS) {
            int load = 0;
            if (count <= g->capacity / sizeof(*g->items) && busiest_engine(g->items, count, &load))
                snprintf(s->values[0], sizeof(s->values[0]), "%d", load);
            return;
        }
        if (rc != PDH_MORE_DATA) goto failed;
        /* With a nonzero short buffer, PDH doesn't promise the required size. */
        if (g->capacity) {
            size = 0;
            if ((DWORD)g->read(g->counter, PDH_FMT_DOUBLE, &size, &count, NULL) != PDH_MORE_DATA)
                goto failed;
        }
        if (!size) goto failed;
        void *larger = realloc(g->items, size);
        if (!larger) goto failed;
        g->capacity = size;
        g->items = larger;
    }
    return;
failed:
    gpu_close(g);
    s->due = now_ms() + 30000; /* Back off on systems with no GPU counters. */
}

#elif defined(__APPLE__)
static int cpu_times(CpuTimes *times) {
    host_cpu_load_info_data_t cpu;
    mach_msg_type_number_t count = HOST_CPU_LOAD_INFO_COUNT;
    host_t host = mach_host_self();
    kern_return_t rc = host_statistics(host, HOST_CPU_LOAD_INFO, (host_info_t)&cpu, &count);
    mach_port_deallocate(mach_task_self(), host);
    if (rc != KERN_SUCCESS) return 0;
    times->idle = cpu.cpu_ticks[CPU_STATE_IDLE];
    for (int i = 0; i < CPU_STATE_MAX; ++i) times->total += cpu.cpu_ticks[i];
    return 1;
}

static int memory_bytes(uint64_t *total, uint64_t *available) {
    size_t bytes = sizeof(*total);
    long page_size = sysconf(_SC_PAGESIZE);
    if (page_size <= 0 || sysctlbyname("hw.memsize", total, &bytes, NULL, 0)) return 0;
    vm_statistics64_data_t vm;
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    host_t host = mach_host_self();
    kern_return_t rc = host_statistics64(host, HOST_VM_INFO64, (host_info64_t)&vm, &count);
    mach_port_deallocate(mach_task_self(), host);
    if (rc != KERN_SUCCESS) return 0;
    *available = ((uint64_t)vm.free_count + vm.inactive_count) * (uint64_t)page_size;
    return 1;
}

static int traffic_read(ZSharpHardwareStats *stats, Traffic *next) {
    (void)stats;
    int mib[] = {CTL_NET, PF_ROUTE, 0, 0, NET_RT_IFLIST2, 0};
    size_t bytes = 0;
    if (sysctl(mib, 6, NULL, &bytes, NULL, 0) || !bytes) return 0;
    unsigned char *buffer = malloc(bytes);
    if (!buffer || sysctl(mib, 6, buffer, &bytes, NULL, 0)) { free(buffer); return 0; }
    /* RTM_IFINFO2 includes 64-bit counters even on fast interfaces. */
    next->rows = calloc(bytes / sizeof(struct if_msghdr2), sizeof(Interface));
    for (size_t at = 0; next->rows && at + 4 <= bytes; ) {
        struct if_msghdr2 msg;
        memcpy(&msg, buffer + at, 4); /* Common message length, version, type. */
        if (msg.ifm_msglen < 4 || msg.ifm_msglen > bytes - at) break;
        if (msg.ifm_type == RTM_IFINFO2 && msg.ifm_msglen >= sizeof(msg)) {
            memcpy(&msg, buffer + at, sizeof(msg));
            if ((msg.ifm_flags & (IFF_UP | IFF_LOOPBACK)) == IFF_UP)
                next->rows[next->count++] = (Interface){msg.ifm_index,
                    msg.ifm_data.ifi_ibytes, msg.ifm_data.ifi_obytes};
        }
        at += msg.ifm_msglen;
    }
    free(buffer);
    return next->count > 0;
}
#else
static int cpu_times(CpuTimes *times) {
    FILE *file = fopen("/proc/stat", "r");
    if (!file) return 0;
    char line[1024];
    uint64_t fields[8] = {0};
    int n = !fgets(line, sizeof(line), file) ? 0 : sscanf(line,
        "cpu %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64
        " %" SCNu64 " %" SCNu64 " %" SCNu64 " %" SCNu64,
        &fields[0], &fields[1], &fields[2], &fields[3],
        &fields[4], &fields[5], &fields[6], &fields[7]);
    fclose(file);
    if (n < 4) return 0;
    /* guest/guest_nice are already accounted for by user/nice. */
    for (int i = 0; i < n; ++i) times->total += fields[i];
    times->idle = fields[3] + fields[4];
    return 1;
}

static int memory_bytes(uint64_t *total, uint64_t *available) {
    FILE *file = fopen("/proc/meminfo", "r");
    if (!file) return 0;
    char line[256];
    int seen = 0;
    while (seen != 3 && fgets(line, sizeof(line), file)) {
        if (sscanf(line, "MemTotal: %" SCNu64, total) == 1) seen |= 1;
        if (sscanf(line, "MemAvailable: %" SCNu64, available) == 1) seen |= 2;
    }
    fclose(file);
    *total *= 1024;
    *available *= 1024;
    return seen == 3;
}

static int traffic_read(ZSharpHardwareStats *stats, Traffic *next) {
    (void)stats;
    FILE *file = fopen("/proc/net/dev", "r");
    if (!file) return 0;
    char line[1024];
    size_t capacity = 0;
    while (fgets(line, sizeof(line), file)) {
        char *colon = strrchr(line, ':');
        if (!colon) continue;
        *colon = '\0';
        const char *name = line + strspn(line, " \t");
        if (!strcmp(name, "lo")) continue;
        unsigned id = if_nametoindex(name);
        uint64_t rx, tx;
        if (!id || sscanf(colon + 1, "%" SCNu64 " %*s %*s %*s %*s %*s %*s %*s %" SCNu64,
                          &rx, &tx) != 2) continue;
        if (next->count == capacity) {
            capacity = capacity ? 2 * capacity : 8;
            Interface *rows = realloc(next->rows, capacity * sizeof(*rows));
            if (!rows) { fclose(file); return 0; }
            next->rows = rows;
        }
        next->rows[next->count++] = (Interface){id, rx, tx};
    }
    int valid = !ferror(file) && next->count > 0;
    fclose(file);
    return valid;
}
#endif

static void cpu_delta(const CpuTimes *before, const CpuTimes *after, Sample *s) {
    if (!before->total || after->total <= before->total || after->idle < before->idle) return;
    uint64_t elapsed = after->total - before->total;
    uint64_t idle = after->idle - before->idle;
    if (idle > elapsed) return;
    unsigned load = (unsigned)(100.0 * (double)(elapsed - idle) / (double)elapsed + 0.5);
    snprintf(s->values[0], sizeof(s->values[0]), "%u", load);
}

static void traffic_delta(const Traffic *before, const Traffic *after, Sample *s) {
    if (after->time <= before->time) return;
    double rx = 0, tx = 0;
    int matched = 0;
    /* Only compare the same adapter across samples. A reconnect or resetting
     * counter must not turn lifetime bytes into a momentary transfer rate. */
    for (size_t i = 0; i < after->count; ++i) {
        const Interface *now = &after->rows[i];
        for (size_t j = 0; j < before->count; ++j) {
            const Interface *old = &before->rows[j];
            if (old->id != now->id) continue;
            if (now->received >= old->received) rx += (double)(now->received - old->received);
            if (now->sent >= old->sent) tx += (double)(now->sent - old->sent);
            matched = 1;
            break;
        }
    }
    if (matched) {
        double seconds = (double)(after->time - before->time) / 1000.0;
        snprintf(s->values[0], sizeof(s->values[0]), "%.0f", rx / seconds);
        snprintf(s->values[1], sizeof(s->values[1]), "%.0f", tx / seconds);
    }
}

static void refresh(ZSharpHardwareStats *stats, enum Counter type) {
    Sample *s = &stats->samples[type];
    s->values[0][0] = s->values[1][0] = '\0';
    s->due = 0;
    if (type == CPU) {
        CpuTimes next = {0};
        if (cpu_times(&next)) cpu_delta(&stats->cpu, &next, s);
        stats->cpu = next;
    } else if (type == MEMORY) {
        uint64_t total = 0, available = 0;
        if (memory_bytes(&total, &available) && total && total >= available) {
            snprintf(s->values[0], sizeof(s->values[0]), "%" PRIu64, total - available);
            snprintf(s->values[1], sizeof(s->values[1]), "%" PRIu64, total);
        }
    } else if (type == NETWORK) {
        Traffic next = {0};
        if (traffic_read(stats, &next)) {
            next.time = now_ms();
            traffic_delta(&stats->traffic, &next, s);
        } else {
            free(next.rows);
            next = (Traffic){0};
        }
        free(stats->traffic.rows);
        stats->traffic = next;
#ifdef _WIN32
    } else if (type == KEYBOARD) {
        keyboard_sample(s);
    } else if (type == GPU) {
        gpu_sample(&stats->gpu, s);
#endif
    }
    /* Start the cache interval after collection. Initializing a driver can
     * itself take longer than one interval on the first read. */
    if (!s->due) s->due = now_ms() + (type == GPU ? 250 : 100);
}

ZSharpHardwareStats *zsharp_hardware_create(void) {
    ZSharpHardwareStats *stats = calloc(1, sizeof(*stats));
    if (!stats) return NULL;
    for (size_t i = 0; i < COUNTER_COUNT; ++i) {
#ifdef _WIN32
        InitializeSRWLock(&stats->samples[i].lock);
#else
        if (pthread_mutex_init(&stats->samples[i].lock, NULL)) {
            while (i > 0) pthread_mutex_destroy(&stats->samples[--i].lock);
            free(stats);
            return NULL;
        }
#endif
    }
    return stats;
}

void zsharp_hardware_free(ZSharpHardwareStats *stats) {
    if (!stats) return;
#ifdef _WIN32
    gpu_close(&stats->gpu);
    if (stats->ip_helper) FreeLibrary(stats->ip_helper);
#else
    for (size_t i = 0; i < COUNTER_COUNT; ++i) pthread_mutex_destroy(&stats->samples[i].lock);
#endif
    free(stats->traffic.rows);
    free(stats);
}

int zsharp_hardware_read(ZSharpHardwareStats *stats, const char *field,
                         char *out, size_t size) {
    if (!out || !size) return 0;
    *out = '\0';
    if (!stats || !field) return 0;
    enum Counter type;
    int slot = 0;
    if (!strcmp(field, "cpuPercent")) type = CPU;
    else if (!strcmp(field, "memoryUsedBytes")) type = MEMORY;
    else if (!strcmp(field, "memoryTotalBytes")) { type = MEMORY; slot = 1; }
    else if (!strcmp(field, "receiveBytesPerSecond")) type = NETWORK;
    else if (!strcmp(field, "sendBytesPerSecond")) { type = NETWORK; slot = 1; }
    else if (!strcmp(field, "keyboardLayout")) type = KEYBOARD;
    else if (!strcmp(field, "gpuPercent")) type = GPU;
    else return 0;
    Sample *sample = &stats->samples[type];
#ifdef _WIN32
    AcquireSRWLockExclusive(&sample->lock);
#else
    pthread_mutex_lock(&sample->lock);
#endif
    if (now_ms() >= sample->due) refresh(stats, type);
    size_t length = strlen(sample->values[slot]);
    int ok = length > 0 && length < size;
    if (ok) memcpy(out, sample->values[slot], length + 1);
#ifdef _WIN32
    ReleaseSRWLockExclusive(&sample->lock);
#else
    pthread_mutex_unlock(&sample->lock);
#endif
    return ok;
}
