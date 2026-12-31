#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef union BenchMaxAlign {
    long long ll;
    double d;
    void *p;
    size_t sz;
} BenchMaxAlign;

typedef struct BenchArenaChunk {
    struct BenchArenaChunk *next;
    size_t cap;
    size_t used;
    BenchMaxAlign data[1];
} BenchArenaChunk;

typedef struct BenchArena {
    BenchArenaChunk *head;
    BenchArenaChunk *current;
    size_t total_used;
} BenchArena;

static void arena_init(BenchArena *a) {
    a->head = NULL;
    a->current = NULL;
    a->total_used = 0u;
}

static void *arena_alloc(BenchArena *a, int64_t bytes) {
    size_t align = sizeof(BenchMaxAlign);
    size_t req;
    size_t aligned;
    BenchArenaChunk *c;
    size_t cap;
    void *ptr;

    if (a == NULL || bytes < 0) {
        fprintf(stderr, "panic: invalid arena_alloc\n");
        exit(1);
    }
    if ((uint64_t)bytes > (uint64_t)(SIZE_MAX - align)) {
        fprintf(stderr, "panic: arena_alloc size overflow\n");
        exit(1);
    }
    req = (bytes == 0) ? align : (size_t)bytes;
    aligned = ((req + align - 1u) / align) * align;
    c = (a->current != NULL) ? a->current : a->head;

    while (c != NULL) {
        if (aligned <= c->cap - c->used) {
            ptr = (uint8_t *)c->data + c->used;
            c->used += aligned;
            a->current = c;
            a->total_used += aligned;
            memset(ptr, 0, aligned);
            return ptr;
        }
        if (c->next == NULL) {
            break;
        }
        c = c->next;
    }

    cap = 65536u;
    if (cap < aligned) {
        cap = aligned;
    }
    if (cap > SIZE_MAX - sizeof(BenchArenaChunk)) {
        fprintf(stderr, "panic: arena_alloc chunk overflow\n");
        exit(1);
    }
    c = (BenchArenaChunk *)malloc(sizeof(BenchArenaChunk) + cap);
    if (c == NULL) {
        fprintf(stderr, "panic: arena_alloc out of memory\n");
        exit(1);
    }
    c->next = NULL;
    c->cap = cap;
    c->used = aligned;
    if (a->head == NULL) {
        a->head = c;
    } else {
        BenchArenaChunk *tail = (a->current != NULL) ? a->current : a->head;
        while (tail->next != NULL) {
            tail = tail->next;
        }
        tail->next = c;
    }
    a->current = c;
    a->total_used += aligned;
    ptr = (uint8_t *)c->data;
    memset(ptr, 0, aligned);
    return ptr;
}

static void arena_destroy(BenchArena *a) {
    BenchArenaChunk *c = a->head;
    while (c != NULL) {
        BenchArenaChunk *next = c->next;
        free(c);
        c = next;
    }
    a->head = NULL;
    a->current = NULL;
    a->total_used = 0u;
}

typedef struct BenchStr {
    const uint8_t *data;
    int32_t len;
} BenchStr;

static bool bench_str_eq(BenchStr a, BenchStr b) {
    if (a.len != b.len) {
        return false;
    }
    if (a.len <= 0) {
        return true;
    }
    if (a.data == NULL || b.data == NULL) {
        return a.data == b.data;
    }
    return memcmp(a.data, b.data, (size_t)a.len) == 0;
}

typedef struct StrBuilder {
    BenchArena *mem;
    uint8_t *data;
    int64_t len;
    int64_t cap;
} StrBuilder;

static StrBuilder sb_new(BenchArena *a) {
    StrBuilder sb;
    int64_t init_cap = 64;
    sb.mem = a;
    sb.data = (uint8_t *)arena_alloc(a, init_cap);
    sb.len = 0;
    sb.cap = init_cap;
    return sb;
}

static void sb_reserve(StrBuilder *sb, int64_t extra) {
    int64_t needed = sb->len + extra;
    int64_t new_cap;
    uint8_t *new_data;
    if (needed <= sb->cap) {
        return;
    }
    new_cap = (sb->cap < 16) ? 16 : sb->cap;
    while (new_cap < needed) {
        new_cap *= 2;
    }
    new_data = (uint8_t *)arena_alloc(sb->mem, new_cap);
    if (sb->len > 0) {
        memcpy(new_data, sb->data, (size_t)sb->len);
    }
    sb->data = new_data;
    sb->cap = new_cap;
}

static void sb_push_byte(StrBuilder *sb, uint8_t b) {
    sb_reserve(sb, 1);
    sb->data[sb->len] = b;
    sb->len += 1;
}

static void sb_push_cstr(StrBuilder *sb, const char *s) {
    int64_t slen = (int64_t)strlen(s);
    if (slen == 0) {
        return;
    }
    sb_reserve(sb, slen);
    memcpy(sb->data + sb->len, s, (size_t)slen);
    sb->len += slen;
}

static void sb_push_i64(StrBuilder *sb, int64_t v) {
    uint64_t mag;
    uint8_t digits[24];
    int32_t count = 0;
    int32_t k;

    if (v == 0) {
        sb_push_byte(sb, (uint8_t)'0');
        return;
    }
    if (v < 0) {
        sb_push_byte(sb, (uint8_t)'-');
        if (v == (-9223372036854775807LL - 1LL)) {
            mag = 9223372036854775808ULL;
        } else {
            mag = (uint64_t)(-v);
        }
    } else {
        mag = (uint64_t)v;
    }
    while (mag > 0u) {
        digits[count] = (uint8_t)('0' + (uint8_t)(mag % 10u));
        mag /= 10u;
        count += 1;
    }
    sb_reserve(sb, (int64_t)count);
    for (k = count - 1; k >= 0; k--) {
        sb->data[sb->len] = digits[k];
        sb->len += 1;
    }
}

static void sb_clear(StrBuilder *sb) {
    sb->len = 0;
}

static BenchStr sb_to_str(StrBuilder *sb) {
    BenchStr out;
    uint8_t *buf;
    if (sb->len == 0) {
        out.data = NULL;
        out.len = 0;
        return out;
    }
    buf = (uint8_t *)arena_alloc(sb->mem, sb->len);
    memcpy(buf, sb->data, (size_t)sb->len);
    out.data = buf;
    out.len = (int32_t)sb->len;
    return out;
}

static BenchStr make_key(StrBuilder *sb, int64_t idx) {
    sb_clear(sb);
    sb_push_cstr(sb, "key_");
    sb_push_i64(sb, idx);
    return sb_to_str(sb);
}

typedef enum MapSlotState {
    SLOT_EMPTY = 0,
    SLOT_OCCUPIED = 1,
    SLOT_TOMBSTONE = 2
} MapSlotState;

typedef struct MapEntryI64 {
    MapSlotState state;
    BenchStr key;
    uint64_t hash;
    int64_t value;
} MapEntryI64;

typedef struct MapGetI64 {
    bool found;
    int64_t value;
} MapGetI64;

typedef struct MapStrI64 {
    BenchArena *mem;
    MapEntryI64 *entries;
    int64_t len;
    int64_t tombstones;
    int64_t cap;
} MapStrI64;

static uint64_t fnv1a_hash(BenchStr s) {
    uint64_t h = 14695981039346656037ULL;
    const uint64_t prime = 1099511628211ULL;
    int32_t i;
    for (i = 0; i < s.len; i++) {
        h ^= (uint64_t)s.data[i];
        h *= prime;
    }
    return h;
}

static MapStrI64 map_i64_with_cap(BenchArena *a, int64_t cap) {
    MapStrI64 m;
    int64_t init_cap = (cap < 16) ? 16 : cap;
    int64_t i;
    m.mem = a;
    m.entries = (MapEntryI64 *)arena_alloc(a, init_cap * (int64_t)sizeof(MapEntryI64));
    for (i = 0; i < init_cap; i++) {
        m.entries[i].state = SLOT_EMPTY;
        m.entries[i].key.data = NULL;
        m.entries[i].key.len = 0;
        m.entries[i].hash = 0u;
        m.entries[i].value = 0;
    }
    m.len = 0;
    m.tombstones = 0;
    m.cap = init_cap;
    return m;
}

static MapStrI64 map_i64_new(BenchArena *a) {
    return map_i64_with_cap(a, 16);
}

static void map_i64_rehash(MapStrI64 *m, int64_t new_cap) {
    MapEntryI64 *new_entries = (MapEntryI64 *)arena_alloc(m->mem, new_cap * (int64_t)sizeof(MapEntryI64));
    MapEntryI64 *old_entries = m->entries;
    int64_t old_cap = m->cap;
    int64_t i;

    for (i = 0; i < new_cap; i++) {
        new_entries[i].state = SLOT_EMPTY;
        new_entries[i].key.data = NULL;
        new_entries[i].key.len = 0;
        new_entries[i].hash = 0u;
        new_entries[i].value = 0;
    }
    for (i = 0; i < old_cap; i++) {
        if (old_entries[i].state == SLOT_OCCUPIED) {
            uint64_t h = old_entries[i].hash;
            int64_t idx = (int64_t)(h % (uint64_t)new_cap);
            while (new_entries[idx].state == SLOT_OCCUPIED) {
                idx += 1;
                if (idx == new_cap) {
                    idx = 0;
                }
            }
            new_entries[idx].state = SLOT_OCCUPIED;
            new_entries[idx].key = old_entries[i].key;
            new_entries[idx].hash = h;
            new_entries[idx].value = old_entries[i].value;
        }
    }
    m->entries = new_entries;
    m->cap = new_cap;
    m->tombstones = 0;
}

static void map_i64_set(MapStrI64 *m, BenchStr key, int64_t val) {
    uint64_t h;
    int64_t idx;
    int64_t first_tombstone = -1;
    int64_t step;

    if ((m->len + m->tombstones + 1) * 10 > m->cap * 7) {
        map_i64_rehash(m, m->cap * 2);
    }
    h = fnv1a_hash(key);
    idx = (int64_t)(h % (uint64_t)m->cap);
    for (step = 0; step < m->cap; step++) {
        MapSlotState st = m->entries[idx].state;
        if (st == SLOT_EMPTY) {
            int64_t target = idx;
            if (first_tombstone >= 0) {
                target = first_tombstone;
                m->tombstones -= 1;
            }
            m->entries[target].state = SLOT_OCCUPIED;
            m->entries[target].key = key;
            m->entries[target].hash = h;
            m->entries[target].value = val;
            m->len += 1;
            return;
        } else if (st == SLOT_TOMBSTONE) {
            if (first_tombstone < 0) {
                first_tombstone = idx;
            }
        } else {
            if (m->entries[idx].hash == h && bench_str_eq(m->entries[idx].key, key)) {
                m->entries[idx].value = val;
                return;
            }
        }
        idx += 1;
        if (idx == m->cap) {
            idx = 0;
        }
    }
    if (first_tombstone >= 0) {
        m->tombstones -= 1;
        m->entries[first_tombstone].state = SLOT_OCCUPIED;
        m->entries[first_tombstone].key = key;
        m->entries[first_tombstone].hash = h;
        m->entries[first_tombstone].value = val;
        m->len += 1;
    }
}

static MapGetI64 map_i64_get(const MapStrI64 *m, BenchStr key) {
    MapGetI64 miss;
    uint64_t h;
    int64_t idx;
    int64_t step;

    miss.found = false;
    miss.value = 0;
    if (m->len == 0) {
        return miss;
    }
    h = fnv1a_hash(key);
    idx = (int64_t)(h % (uint64_t)m->cap);
    for (step = 0; step < m->cap; step++) {
        MapSlotState st = m->entries[idx].state;
        if (st == SLOT_EMPTY) {
            return miss;
        }
        if (st == SLOT_OCCUPIED && m->entries[idx].hash == h && bench_str_eq(m->entries[idx].key, key)) {
            MapGetI64 hit;
            hit.found = true;
            hit.value = m->entries[idx].value;
            return hit;
        }
        idx += 1;
        if (idx == m->cap) {
            idx = 0;
        }
    }
    return miss;
}

static bool map_i64_remove(MapStrI64 *m, BenchStr key) {
    uint64_t h;
    int64_t idx;
    int64_t step;

    if (m->len == 0) {
        return false;
    }
    h = fnv1a_hash(key);
    idx = (int64_t)(h % (uint64_t)m->cap);
    for (step = 0; step < m->cap; step++) {
        MapSlotState st = m->entries[idx].state;
        if (st == SLOT_EMPTY) {
            return false;
        }
        if (st == SLOT_OCCUPIED && m->entries[idx].hash == h && bench_str_eq(m->entries[idx].key, key)) {
            m->entries[idx].state = SLOT_TOMBSTONE;
            m->entries[idx].key.data = NULL;
            m->entries[idx].key.len = 0;
            m->entries[idx].hash = 0u;
            m->entries[idx].value = 0;
            m->len -= 1;
            m->tombstones += 1;
            return true;
        }
        idx += 1;
        if (idx == m->cap) {
            idx = 0;
        }
    }
    return false;
}

int main(void) {
    const int32_t n_insert = 20000;
    const int32_t n_lookups = 60000;
    const int32_t n_remove = 5000;
    BenchArena mem;
    StrBuilder sb;
    MapStrI64 m;
    int64_t checksum = 0;
    int32_t i;
    int32_t q;
    int32_t r;

    arena_init(&mem);
    sb = sb_new(&mem);
    m = map_i64_new(&mem);

    for (i = 0; i < n_insert; i++) {
        BenchStr key = make_key(&sb, (int64_t)i);
        map_i64_set(&m, key, (int64_t)i * 17 + 3);
    }

    for (q = 0; q < n_lookups; q++) {
        int64_t idx = ((int64_t)q * 7919) % 25000;
        BenchStr key = make_key(&sb, idx);
        MapGetI64 res = map_i64_get(&m, key);
        if (res.found) {
            checksum += res.value + 1;
        } else {
            checksum += 1;
        }
    }

    for (r = 0; r < n_remove; r++) {
        BenchStr key = make_key(&sb, (int64_t)r * 4);
        if (map_i64_remove(&m, key)) {
            checksum += 7;
        }
    }

    for (i = 0; i < n_insert; i++) {
        BenchStr key = make_key(&sb, (int64_t)i);
        MapGetI64 res = map_i64_get(&m, key);
        if (res.found) {
            checksum += res.value;
        } else {
            checksum += 3;
        }
    }

    printf("len=%lld\n", (long long)m.len);
    printf("checksum=%lld\n", (long long)checksum);

    arena_destroy(&mem);
    return 0;
}
