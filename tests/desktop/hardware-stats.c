/* Include the backend to test counter arithmetic with deterministic inputs,
 * even when the build host lacks a GPU or an active network connection. */
#include "desktop/hardware_stats.c"

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
        return 1; \
    } \
} while (0)

static int deltas(void) {
    Sample s = {0};
    CpuTimes before = {200, 600}, after = {275, 700};
    cpu_delta(&before, &after, &s);
    CHECK(!strcmp(s.values[0], "25"));
    cpu_delta(&before, &(CpuTimes){300, 700}, &s);
    CHECK(!strcmp(s.values[0], "0"));
    s.values[0][0] = 0;
    cpu_delta(&after, &before, &s);
    CHECK(!s.values[0][0]);

    Interface previous[] = {{1, 100, 0}, {2, 250, 100}, {3, 1000, 400}};
    Interface current[] = {{1, 300, 25}, {2, 0, 225}, {4, 8000000, 20000}};
    Traffic older = {previous, 3, 500}, newer = {current, 3, 750};
    traffic_delta(&older, &older, &s);
    CHECK(!s.values[0][0] && !s.values[1][0]);
    traffic_delta(&older, &newer, &s);
    CHECK(!strcmp(s.values[0], "800") && !strcmp(s.values[1], "600"));
    newer.rows = previous;
    traffic_delta(&older, &newer, &s);
    CHECK(!strcmp(s.values[0], "0") && !strcmp(s.values[1], "0"));
#ifdef _WIN32
#ifdef ZSHARP_GPU_NODE_SAMPLING
    CHECK(engine_utilization(0, 250) == 0);
    CHECK(engine_utilization(1250000, 250) == 50);
    CHECK(engine_utilization(5000000, 250) == 100);
#endif
    WCHAR first[] = L"pid_20_luid_0x0_0x4_phys_0_eng_0_engtype_3D";
    WCHAR second[] = L"pid_25_luid_0x0_0x4_phys_0_eng_0_engtype_3D#3";
    WCHAR other[] = L"pid_20_luid_0x0_0x3_phys_0_eng_0_engtype_3D";
    WCHAR copy[] = L"pid_20_luid_0x0_0x4_phys_0_eng_1_engtype_Copy";
    PDH_FMT_COUNTERVALUE_ITEM_W items[] = {
        {.szName = first, .FmtValue = {.doubleValue = 25.6}},
        {.szName = second, .FmtValue = {.CStatus = PDH_CSTATUS_NEW_DATA, .doubleValue = 15}},
        {.szName = other, .FmtValue = {.doubleValue = 35}},
        {.szName = copy, .FmtValue = {.doubleValue = 40}},
        {.szName = copy, .FmtValue = {.CStatus = PDH_CSTATUS_INVALID_DATA, .doubleValue = 99}},
        {.szName = first, .FmtValue = {.doubleValue = NAN}}
    };
    int peak;
    CHECK(busiest_engine(items, ARRAYSIZE(items), &peak) && peak == 41);
    PDH_FMT_COUNTERVALUE_ITEM_W single = {.szName = first};
    CHECK(busiest_engine(&single, 1, &peak) && peak == 0);
    single.FmtValue.doubleValue = 101;
    CHECK(busiest_engine(&single, 1, &peak) && peak == 100);
    CHECK(!busiest_engine(&single, 0, &peak));
#endif
    return 0;
}

typedef struct {
    ZSharpHardwareStats *stats;
    int ok;
} Reader;

static int numeric(const char *s) {
    return *s && strspn(s, "0123456789") == strlen(s);
}

#ifdef _WIN32
static DWORD WINAPI run_reader(void *data)
#else
static void *run_reader(void *data)
#endif
{
    Reader *r = data;
    char out[32];
    for (int i = 0; i < 1000; ++i) {
        if (!zsharp_hardware_read(r->stats, "memoryTotalBytes", out, sizeof(out)) ||
            !numeric(out) || strtoull(out, NULL, 10) == 0) return 0;
        if (zsharp_hardware_read(r->stats, "cpuPercent", out, sizeof(out)) &&
            (!numeric(out) || strtoull(out, NULL, 10) > 100)) return 0;
    }
    r->ok = 1;
    return 0;
}

int main(void) {
    CHECK(deltas() == 0);
    char out[32] = "stale";
    ZSharpHardwareStats *stats = zsharp_hardware_create();
    CHECK(stats);
    CHECK(!zsharp_hardware_read(NULL, "cpuPercent", out, sizeof(out)) && !out[0]);
    CHECK(!zsharp_hardware_read(stats, "unknown", out, sizeof(out)) && !out[0]);
    CHECK(!zsharp_hardware_read(stats, NULL, out, sizeof(out)));
    CHECK(!zsharp_hardware_read(stats, "memoryTotalBytes", NULL, 12));
    CHECK(!zsharp_hardware_read(stats, "memoryTotalBytes", out, 0));
    CHECK(!zsharp_hardware_read(stats, "memoryTotalBytes", out, 1) && !out[0]);
    CHECK(zsharp_hardware_read(stats, "memoryTotalBytes", out, sizeof(out)));
    uint64_t total = strtoull(out, NULL, 10);
    CHECK(total && zsharp_hardware_read(stats, "memoryUsedBytes", out, sizeof(out)));
    CHECK(!stats->samples[GPU].due && !stats->samples[NETWORK].due);
    CHECK(numeric(out) && strtoull(out, NULL, 10) <= total);
    CHECK(!zsharp_hardware_read(stats, "cpuPercent", out, sizeof(out)) && !out[0]);
    CHECK(!zsharp_hardware_read(stats, "receiveBytesPerSecond", out, sizeof(out)) && !out[0]);
    CHECK(!zsharp_hardware_read(stats, "gpuPercent", out, sizeof(out)) && !out[0]);
    Reader readers[4] = {0};
    for (size_t i = 0; i < 4; ++i) readers[i].stats = stats;
#ifdef _WIN32
    HANDLE threads[4];
    for (size_t i = 0; i < 4; ++i) {
        threads[i] = CreateThread(NULL, 0, run_reader, &readers[i], 0, NULL);
        CHECK(threads[i]);
    }
    CHECK(WaitForMultipleObjects(4, threads, TRUE, 5000) == WAIT_OBJECT_0);
    for (size_t i = 0; i < 4; ++i) CloseHandle(threads[i]);
    Sleep(350);
#else
    pthread_t threads[4];
    for (size_t i = 0; i < 4; ++i)
        CHECK(!pthread_create(&threads[i], NULL, run_reader, &readers[i]));
    for (size_t i = 0; i < 4; ++i) CHECK(!pthread_join(threads[i], NULL));
    nanosleep(&(struct timespec){0, 350000000}, NULL);
#endif
    for (size_t i = 0; i < 4; ++i) CHECK(readers[i].ok);
    CHECK(zsharp_hardware_read(stats, "cpuPercent", out, sizeof(out)));
    CHECK(numeric(out) && strtoull(out, NULL, 10) <= 100);
    printf("cpuPercent=%s memoryTotalBytes=%" PRIu64, out, total);
#ifdef ZSHARP_GPU_NODE_SAMPLING
    printf(" gpuNodes=%zu", stats->gpu.engines.count);
#endif
    const char *optional[] = {"receiveBytesPerSecond", "sendBytesPerSecond", "gpuPercent", "keyboardLayout"};
    for (size_t i = 0; i < 4; ++i) {
        int valid = zsharp_hardware_read(stats, optional[i], out, sizeof(out));
        if (!valid) CHECK(!out[0]);
        else if (i == 3) CHECK(*out && strspn(out, "ABCDEFGHIJKLMNOPQRSTUVWXYZ") == strlen(out));
        else CHECK(numeric(out) && (i != 2 || strtoull(out, NULL, 10) <= 100));
        printf(" %s=%s", optional[i], valid ? out : "unavailable");
    }
    puts("");
    zsharp_hardware_free(stats);
    zsharp_hardware_free(NULL);
    puts("PASS: on-demand hardware counters, shared reads, reset handling and unavailable data");
    return 0;
}
