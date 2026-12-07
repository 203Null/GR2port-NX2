struct ReplaySample { uint32_t ms, buttons; uint8_t values[6]; };
static struct ReplaySample *timeline;
static size_t timeline_count, timeline_next;
static uint64_t replay_start;
static uint32_t replay_skip;

bool gr2PadStartReplay(const char *path, uint32_t skip_ms) {
    FILE *file = path ? fopen(path, "r") : NULL;
    if (!file) return false;
    struct ReplaySample *staged = NULL;
    size_t count = 0, capacity = 0;
    char line[128];
    bool accepted = true;
    while (fgets(line, sizeof(line), file)) {
        unsigned fields[8];
        char extra;
        if (sscanf(line, "%u %u %u %u %u %u %u %u %c", &fields[0], &fields[1], &fields[2], &fields[3],
                   &fields[4], &fields[5], &fields[6], &fields[7], &extra) != 8 ||
            (count && fields[0] < staged[count - 1].ms) || count == 32768) {
            accepted = false;
            break;
        }
        for (size_t i = 2; i < 8; ++i) if (fields[i] > 255) accepted = false;
        if (!accepted) break;
        if (count == capacity) {
            const size_t next = capacity ? capacity * 2 : 256;
            struct ReplaySample *buffer = realloc(staged, next * sizeof(*staged));
            if (!buffer) {
                accepted = false;
                break;
            }
            staged = buffer;
            capacity = next;
        }
        struct ReplaySample sample = {.ms=fields[0], .buttons=fields[1]};
        for (size_t i = 0; i < 6; ++i) sample.values[i] = (uint8_t)fields[i + 2];
        staged[count++] = sample;
    }
    if (ferror(file)) accepted = false;
    fclose(file);
    if (!accepted || !count) {
        free(staged);
        return false;
    }
    free(timeline);
    timeline = staged;
    timeline_count = count;
    timeline_next = 0;
    replay_skip = skip_ms;
    replay_start = monotonic_us();
    if (caller_trace) caller_trace(GR2_PAD_REPLAY, "explicit replay armed", 0);
    return true;
}

static bool replay_sample(struct PadData *sample) {
    if (!timeline) return false;
    const uint64_t elapsed = (monotonic_us() - replay_start) / 1000 + replay_skip;
    while (timeline_next < timeline_count && timeline[timeline_next].ms <= elapsed) ++timeline_next;
    if (timeline_next == timeline_count && elapsed > (uint64_t)timeline[timeline_count - 1].ms + 500) {
        free(timeline);
        timeline = NULL;
        if (caller_trace) caller_trace(GR2_PAD_REPLAY, "replay finished", 0);
        return false;
    }
    sample->connected = 1;
    sample->connected_count = 1;
    if (!timeline_next) return true;
    const struct ReplaySample *current = &timeline[timeline_next - 1];
    sample->buttons = current->buttons;
    sample->left_x = current->values[0];
    sample->left_y = current->values[1];
    sample->right_x = current->values[2];
    sample->right_y = current->values[3];
    sample->l2 = current->values[4];
    sample->r2 = current->values[5];
    return true;
}
