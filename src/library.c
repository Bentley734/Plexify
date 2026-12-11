#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "library.h"

static size_t field_length(const char *field, size_t width) {
    const char *end = memchr(field, 0, width);
    return end ? (size_t)(end - field) : width;
}

static char *store_field(char **cursor, const char *field, size_t length) {
    char *out = *cursor;
    memcpy(out, field, length);
    out[length] = 0;
    *cursor += length + 1;
    return out;
}

int track_init(struct track *track, const plex_item *item) {
    if (!track || !item) return -1;
    int genres = item->genre_count;
    if (genres < 0 || genres > PLEX_MAX_GENRES) genres = 0;
    struct track packed = { .item = {
        .track_number = item->track_number, .disc_number = item->disc_number,
        .album_year = item->album_year, .genre_count = genres, .secs = item->secs
    } };
    struct field {
        const char *source;
        size_t width, length;
        const char **dest;
    } fields[] = {
        { item->id, sizeof item->id, 0, &packed.item.id },
        { item->album_id, sizeof item->album_id, 0, &packed.item.album_id },
        { item->name, sizeof item->name, 0, &packed.item.name },
        { item->artist, sizeof item->artist, 0, &packed.item.artist },
        { item->album_name, sizeof item->album_name, 0, &packed.item.album_name },
        { item->album_artist, sizeof item->album_artist, 0, &packed.item.album_artist },
    };
    size_t pointer_bytes = (size_t)genres * sizeof(const char *);
    size_t storage_bytes = pointer_bytes;
    for (size_t i = 0; i < sizeof fields / sizeof *fields; i++) {
        fields[i].length = field_length(fields[i].source, fields[i].width);
        storage_bytes += fields[i].length + 1;
    }
    size_t genre_lengths[PLEX_MAX_GENRES];
    for (int i = 0; i < genres; i++) {
        genre_lengths[i] = field_length(item->genres[i], sizeof item->genres[i]);
        storage_bytes += genre_lengths[i] + 1;
    }
    char label[sizeof item->artist + sizeof item->name + 4];
    if (item->artist[0]) {
        snprintf(label, sizeof label, "%.*s - %.*s", (int)sizeof item->artist, item->artist,
                 (int)sizeof item->name, item->name);
    } else {
        const char *name = item->name[0] ? item->name : item->id;
        int width = (int)(item->name[0] ? sizeof item->name : sizeof item->id);
        snprintf(label, sizeof label, "%.*s", width, name);
    }
    for (char *c = label; *c; c++) if (*c == '\n' || *c == '\r' || *c == '\t') *c = ' ';
    size_t label_len = strlen(label);
    packed.storage = malloc(storage_bytes + label_len + 1);
    if (!packed.storage) return -1;
    const char **genre_names = packed.storage;
    char *cursor = (char *)packed.storage + pointer_bytes;
    for (size_t i = 0; i < sizeof fields / sizeof *fields; i++)
        *fields[i].dest = store_field(&cursor, fields[i].source, fields[i].length);
    for (int i = 0; i < genres; i++)
        genre_names[i] = store_field(&cursor, item->genres[i], genre_lengths[i]);
    packed.item.genres = genres ? genre_names : NULL;
    packed.label = store_field(&cursor, label, label_len);
    *track = packed;
    return 0;
}

void track_clear(struct track *track) {
    free(track->storage);
    *track = (struct track){0};
}

enum { ARTISTS, ALBUMS, GENRES, SONGS, ARTIST_ALBUMS, KIND_COUNT };
static const char *const kinds[] = {"artists", "albums", "genres", "songs", "artistalbums"};

struct library_entry {
    const char *title, *subtitle, *key;
    int track, disc, number, bucket;
};

struct library_hit {
    int kind, id;
};

// Fold basic Latin case and Latin-1/Extended-A accents for the A-Z index
// and search. Other scripts keep their UTF-8 and are indexed under #.
static unsigned fold_latin(unsigned c) {
    static const char latin[] =
        "aaaaaaaceeeeiiii"  // U+00C0
        "dnooooo.ouuuuyts"
        "aaaaaaaceeeeiiii"
        "dnooooo.ouuuuyty"
        "aaaaaaccccccccdd"  // U+0100
        "ddeeeeeeeeeegggg"
        "gggghhhhiiiiiiii"
        "ii..jjkkkllllll."
        ".llnnnnnn.nnoooo"
        "oooorrrrrrssssss"
        "ssttttttuuuuuuuu"
        "uuuuwwyyyzzzzzzs";
    if (c >= 'A' && c <= 'Z') return c + ('a' - 'A');
    if (c >= 0xc0 && c < 0x180 && latin[c - 0xc0] != '.') return (unsigned)latin[c - 0xc0];
    return c;
}

static unsigned next_character(const char **text) {
    const unsigned char *s = (const unsigned char *)*text;
    unsigned first = s[0];
    (*text)++;
    if (first < 0xc2 || first > 0xf4) return first;
    int width = first < 0xe0 ? 2 : first < 0xf0 ? 3 : 4;
    unsigned value = first & (0x7f >> width);
    for (int i = 1; i < width; i++) {
        if ((s[i] & 0xc0) != 0x80) return first;
        value = (value << 6) | (s[i] & 0x3f);
    }
    if ((width == 3 && value < 0x800) || (width == 4 && value < 0x10000) ||
        (value >= 0xd800 && value <= 0xdfff) || value > 0x10ffff) return first;
    *text += width - 1;
    return value;
}

static unsigned fold_character(unsigned c) {
    if (c >= 0x300 && c <= 0x36f) return 0;
    if (c <= ' ' || c == 0xa0) return ' ';
    return fold_latin(c);
}

static unsigned next_folded(const char **text) {
    while (**text) {
        unsigned c = fold_character(next_character(text));
        if (c) return c;
    }
    return 0;
}

static unsigned first_folded(const char **text) {
    unsigned c;
    do { c = next_folded(text); } while (c == ' ');
    return c;
}

static int letter_bucket(unsigned c) {
    return c >= 'a' && c <= 'z' ? (int)(c - 'a') + 1 : 0;
}

static int title_order(const char *a, const char *b) {
    unsigned x = first_folded(&a), y = first_folded(&b);
    while (x && x == y) { x = next_folded(&a); y = next_folded(&b); }
    return (int)x - (int)y;
}

static int group_order(const struct library_entry *a, const struct library_entry *b) {
    int order = strcasecmp(a->title, b->title);
    return order ? order : strcasecmp(a->key, b->key);
}

static int entry_order(const void *a_, const void *b_) {
    const struct library_entry *a = a_, *b = b_;
    int order = a->bucket - b->bucket;
    if (order) return order;
    order = title_order(a->title, b->title);
    if (order) return order;
    order = group_order(a, b);
    if (order) return order;
    if (a->disc != b->disc) return a->disc - b->disc;
    if (a->number != b->number) return a->number - b->number;
    if (a->track != b->track) return a->track - b->track;
    return strcmp(a->title, b->title);
}

static int build_section(struct library_section *s, const struct track *tracks, int n, int kind) {
    size_t capacity = 0;
    for (int i = 0; i < n; i++) capacity += kind == GENRES ? (size_t)tracks[i].item.genre_count : 1;
    if (!capacity) return 0;
    if (capacity > INT_MAX || capacity > SIZE_MAX / sizeof *s->entries ||
        capacity + 1 > SIZE_MAX / sizeof *s->starts) return -1;
    struct library_entry *entries = malloc(capacity * sizeof *entries);
    int *starts = malloc((capacity + 1) * sizeof *starts);
    if (!entries || !starts) { free(entries); free(starts); return -1; }
    int used = 0;
    for (int i = 0; i < n; i++) {
        const struct track_metadata *item = &tracks[i].item;
        if (kind == ARTISTS) {
            const char *name = item->artist[0] ? item->artist : "Unknown artist";
            entries[used++] = (struct library_entry){ .title = name, .subtitle = "", .key = "", .track = i };
        } else if (kind == ALBUMS) {
            const char *name = item->album_name[0] ? item->album_name : "Unknown album";
            const char *credit = item->album_artist[0] ? item->album_artist : item->artist;
            const char *key = item->album_id[0] ? item->album_id : credit;
            int disc = item->disc_number > 0 ? item->disc_number : 1;
            int number = item->track_number > 0 ? item->track_number : INT_MAX;
            entries[used++] = (struct library_entry){ name, credit, key, i, disc, number, 0 };
        } else if (kind == SONGS) {
            const char *name = item->name[0] ? item->name : item->id;
            entries[used++] = (struct library_entry){ .title = name, .subtitle = item->artist,
                                                      .key = item->artist, .track = i };
        } else {
            for (int j = 0; j < item->genre_count; j++)
                if (item->genres[j][0]) entries[used++] = (struct library_entry){
                    .title = item->genres[j], .subtitle = "", .key = "", .track = i };
        }
    }
    for (int i = 0; i < used; i++) {
        const char *title = entries[i].title;
        entries[i].bucket = letter_bucket(first_folded(&title));
    }
    qsort(entries, (size_t)used, sizeof *entries, entry_order);
    int kept = 0;
    for (int i = 0; i < used; i++) {
        int same_group = kind != SONGS && kept && !group_order(&entries[kept - 1], &entries[i]);
        if (same_group && entries[kept - 1].track == entries[i].track) continue;
        if (!same_group) starts[s->groups++] = kept;
        entries[kept++] = entries[i];
    }
    starts[s->groups] = kept;
    s->entries = entries;
    s->starts = starts;
    return 0;
}

static int index_order(const void *a, const void *b) {
    return *(const int *)a - *(const int *)b;
}

static int build_artist_albums(struct library *lib) {
    const struct library_section *artists = &lib->sections[ARTISTS], *albums = &lib->sections[ALBUMS];
    if (!artists->groups || !albums->groups) return 0;
    int *by_track = malloc((size_t)lib->count * sizeof *by_track);
    int *ids = malloc((size_t)lib->count * sizeof *ids);
    int *starts = malloc(((size_t)artists->groups + 1) * sizeof *starts);
    if (!by_track || !ids || !starts) { free(by_track); free(ids); free(starts); return -1; }
    for (int album = 0; album < albums->groups; album++)
        for (int i = albums->starts[album]; i < albums->starts[album + 1]; i++)
            by_track[albums->entries[i].track] = album;
    int used = 0;
    for (int artist = 0; artist < artists->groups; artist++) {
        starts[artist] = used;
        for (int i = artists->starts[artist]; i < artists->starts[artist + 1]; i++)
            ids[used++] = by_track[artists->entries[i].track];
        int first = starts[artist];
        qsort(ids + first, (size_t)(used - first), sizeof *ids, index_order);
        int unique = first;
        for (int i = first; i < used; i++)
            if (unique == first || ids[unique - 1] != ids[i]) ids[unique++] = ids[i];
        used = unique;
    }
    starts[artists->groups] = used;
    free(by_track);
    lib->artist_album_ids = ids;
    lib->artist_album_starts = starts;
    return 0;
}

void library_clear(struct library *lib) {
    for (int i = 0; i <= SONGS; i++) {
        free(lib->sections[i].entries);
        free(lib->sections[i].starts);
        lib->sections[i] = (struct library_section){0};
    }
    free(lib->artist_album_ids);
    free(lib->artist_album_starts);
    lib->artist_album_ids = lib->artist_album_starts = NULL;
    free(lib->search_hits);
    lib->search_hits = NULL;
    lib->search_count = 0;
    lib->search_query[0] = 0;
    lib->tracks = NULL;
    lib->count = 0;
}

int library_rebuild(struct library *lib, const struct track *tracks, int count) {
    library_clear(lib);
    lib->revision = lib->revision == INT_MAX ? 1 : lib->revision + 1;
    lib->tracks = tracks;
    lib->count = count;
    int result = 0;
    for (int kind = 0; kind <= SONGS; kind++)
        if (build_section(&lib->sections[kind], tracks, count, kind)) result = -1;
    if (build_artist_albums(lib)) result = -1;
    return result;
}

static int number(const char **s, int minimum, int *out) {
    char *end;
    errno = 0;
    long value = strtol(*s, &end, 10);
    if (end == *s || errno || value < minimum || value > INT_MAX || (*end && *end != ' ')) return -1;
    *out = (int)value;
    *s = end;
    return 0;
}

static int end_args(const char *s) {
    while (*s == ' ') s++;
    return !*s;
}

static int pick_index(const struct library *lib, const char *args, int count) {
    int revision, index;
    if (number(&args, 1, &revision) || number(&args, 0, &index) || !end_args(args) ||
        revision != lib->revision || index >= count) return -1;
    return index;
}

int library_pick(const struct library *lib, const char *args) {
    return pick_index(lib, args, lib->count);
}

int library_album_tracks(const struct library *lib, const char *args, int *tracks, int capacity) {
    const struct library_section *albums = &lib->sections[ALBUMS];
    int group = pick_index(lib, args, albums->groups);
    if (group < 0 || !tracks) return -1;
    int first = albums->starts[group], total = albums->starts[group + 1] - first;
    if (total > capacity) return -1;
    for (int i = 0; i < total; i++) {
        int index = albums->entries[first + i].track;
        if (index < 0 || index >= lib->count) return -1;
    }
    for (int i = 0; i < total; i++) tracks[i] = albums->entries[first + i].track;
    return total;
}

static void clean_field(const char *text, char *out, size_t size) {
    size_t n = strlen(text);
    if (n >= size) {
        n = size - 1;
        while (n && ((unsigned char)text[n] & 0xc0) == 0x80) --n;
    }
    for (size_t i = 0; i < n; i++)
        out[i] = (unsigned char)text[i] < 32 || text[i] == '~' ? ' ' : text[i];
    out[n] = 0;
}

static int album_year(const struct library *lib, int id) {
    const struct library_section *albums = &lib->sections[ALBUMS];
    for (int i = albums->starts[id]; i < albums->starts[id + 1]; i++) {
        int year = lib->tracks[albums->entries[i].track].item.album_year;
        if (year > 0) return year;
    }
    return 0;
}

static int reply_row(char *out, size_t size, int *written, char kind, int id,
                     const char *title, const char *subtitle) {
    char a[65], b[41], row[128];
    clean_field(title, a, sizeof a);
    clean_field(subtitle, b, sizeof b);
    int len = snprintf(row, sizeof row, "\n%c%d\t%s\t%s", kind, id, a, b);
    if (len < 0 || (size_t)len >= sizeof row || (size_t)len >= size - (size_t)*written) return -1;
    memcpy(out + *written, row, (size_t)len + 1);
    *written += len;
    return 0;
}

static int group_row(const struct library *lib, int kind, int id, char row_kind,
                     char *out, size_t size, int *written) {
    const struct library_section *section = &lib->sections[kind];
    const struct library_entry *item = &section->entries[section->starts[id]];
    const char *subtitle = item->subtitle;
    char formatted[192];
    int year = kind == ALBUMS ? album_year(lib, id) : 0;
    if (year) {
        snprintf(formatted, sizeof formatted, "%d%s%s", year, subtitle[0] ? " - " : "", subtitle);
        subtitle = formatted;
    }
    return reply_row(out, size, written, row_kind, id, item->title, subtitle);
}

static int song_row(const struct library *lib, int kind, int id, char *out, size_t size, int *written) {
    const struct track_metadata *item = &lib->tracks[id].item;
    const char *title = item->name[0] ? item->name : item->id;
    char formatted[192];
    if (kind == ALBUMS && item->track_number > 0) {
        if (item->disc_number > 1)
            snprintf(formatted, sizeof formatted, "%d.%02d  %s", item->disc_number, item->track_number, title);
        else
            snprintf(formatted, sizeof formatted, "%02d  %s", item->track_number, title);
        title = formatted;
    }
    return reply_row(out, size, written, 'o', id, title, item->artist);
}

static int sorted_song(const struct library *lib, int offset) {
    const struct library_section *songs = &lib->sections[SONGS];
    return songs->starts ? songs->entries[offset].track : offset;
}

static int read_kind(const char **query) {
    const char *end = strchr(*query, ' ');
    if (!end) return KIND_COUNT;
    size_t len = (size_t)(end - *query);
    int kind = 0;
    for (; kind < KIND_COUNT; kind++) {
        if (len == strlen(kinds[kind]) && !memcmp(*query, kinds[kind], len)) break;
    }
    *query = end;
    return kind;
}

static int jump_offset(const struct library_section *section, int bucket) {
    int low = 0, high = section->groups;
    while (low < high) {
        int mid = low + (high - low) / 2;
        if (section->entries[section->starts[mid]].bucket < bucket) low = mid + 1;
        else high = mid;
    }
    if (low == section->groups || section->entries[section->starts[low]].bucket != bucket) return -1;
    return low;
}

static int browse_page(const struct library *lib, int kind, int group, int offset, int count, int bucket,
                       char *out, size_t size) {
    int section_kind = kind == ARTIST_ALBUMS ? ALBUMS : kind;
    const struct library_section *section = &lib->sections[section_kind];
    int groups = kind == ARTIST_ALBUMS || (kind != SONGS && group < 0);
    int base = 0, total = kind == SONGS ? lib->count : section->groups;
    if (kind == ARTIST_ALBUMS) {
        base = lib->artist_album_starts[group];
        total = lib->artist_album_starts[group + 1] - base;
    } else if (group >= 0) {
        base = section->starts[group];
        total = section->starts[group + 1] - base;
    }
    if (bucket >= 0) offset = jump_offset(section, bucket);
    int written = bucket < 0 ? snprintf(out, size, "%d %d", total, lib->revision) :
                               snprintf(out, size, "%d %d %d", total, lib->revision, offset);
    if (offset < 0 || written < 0 || (size_t)written >= size) return written;
    int rows = count < 12 ? count : 12;
    for (int i = 0; i < rows && offset < total; i++, offset++) {
        if (groups) {
            int id = kind == ARTIST_ALBUMS ? lib->artist_album_ids[base + offset] : offset;
            if (group_row(lib, section_kind, id, 'g', out, size, &written)) break;
        } else {
            int id = kind == SONGS ? sorted_song(lib, offset) : section->entries[base + offset].track;
            if (song_row(lib, kind, id, out, size, &written)) break;
        }
    }
    return written;
}

int library_reply(const struct library *lib, const char *query, char *out, size_t size) {
    const char *args = query;
    int kind = read_kind(&args), group, offset, count, revision;
    if (kind == KIND_COUNT || number(&args, -1, &group) || number(&args, 0, &offset) ||
        number(&args, 1, &count) || number(&args, 0, &revision) || !end_args(args) ||
        (group >= 0 && (kind == SONGS || revision != lib->revision)) ||
        (kind == ARTIST_ALBUMS && (group < 0 || group >= lib->sections[ARTISTS].groups || !lib->artist_album_starts)) ||
        (kind <= GENRES && group >= lib->sections[kind].groups))
        return snprintf(out, size, "0 %d", lib->revision);
    return browse_page(lib, kind, group, offset, count, -1, out, size);
}

int library_jump_reply(const struct library *lib, const char *query, char *out, size_t size) {
    const char *args = query;
    int kind = read_kind(&args), count;
    while (*args == ' ') args++;
    int letter = (unsigned char)*args;
    if (kind > SONGS || !letter || args[1] != ' ' ||
        (letter != '#' && (letter < 'A' || letter > 'Z')))
        return snprintf(out, size, "0 %d -1", lib->revision);
    args++;
    if (number(&args, 1, &count) || !end_args(args)) return snprintf(out, size, "0 %d -1", lib->revision);
    int bucket = letter == '#' ? 0 : letter - 'A' + 1;
    return browse_page(lib, kind, -1, 0, count, bucket, out, size);
}

static void normalize(const char *text, char *out, size_t size) {
    size_t used = 0;
    while (*text) {
        const char *start = text;
        unsigned c = fold_character(next_character(&text));
        if (!c || (c == ' ' && (!used || out[used - 1] == ' '))) continue;
        size_t width = c < 0x80 ? 1 : (size_t)(text - start);
        if (width >= size - used) break;
        if (c < 0x80) out[used] = (char)c;
        else memcpy(out + used, start, width);
        used += width;
    }
    if (used && out[used - 1] == ' ') used--;
    out[used] = 0;
}

static int search_match(const char *const *terms, int count, const char *title, const char *artist, const char *album) {
    char a[sizeof ((plex_item *)0)->name], b[sizeof ((plex_item *)0)->artist], c[sizeof ((plex_item *)0)->album_name];
    normalize(title, a, sizeof a);
    normalize(artist, b, sizeof b);
    normalize(album, c, sizeof c);
    for (int i = 0; i < count; i++)
        if (!strstr(a, terms[i]) && !strstr(b, terms[i]) && !strstr(c, terms[i])) return 0;
    return 1;
}

static int cache_search(struct library *lib, const char *query) {
    if (!strcmp(lib->search_query, query)) return 0;
    if (!lib->search_hits) {
        size_t capacity = (size_t)lib->count + (size_t)lib->sections[ARTISTS].groups + (size_t)lib->sections[ALBUMS].groups;
        if (capacity > INT_MAX || capacity > SIZE_MAX / sizeof *lib->search_hits) return -1;
        if (!capacity) return 0;
        lib->search_hits = malloc(capacity * sizeof *lib->search_hits);
        if (!lib->search_hits) return -1;
    }
    char words[LIBRARY_SEARCH_BYTES + 1];
    const char *terms[LIBRARY_SEARCH_BYTES / 2 + 1];
    strcpy(words, query);
    int terms_count = 0;
    for (char *word = words; word;) {
        char *split = strchr(word, ' ');
        if (split) *split++ = 0;
        terms[terms_count++] = word;
        word = split;
    }
    int found = 0;
    for (int kind = ARTISTS; kind <= ALBUMS; kind++) {
        const struct library_section *section = &lib->sections[kind];
        for (int id = 0; id < section->groups; id++) {
            const struct library_entry *item = &section->entries[section->starts[id]];
            if (search_match(terms, terms_count, item->title, item->subtitle, ""))
                lib->search_hits[found++] = (struct library_hit){ kind, id };
        }
    }
    for (int i = 0; i < lib->count; i++) {
        int id = sorted_song(lib, i);
        const struct track_metadata *item = &lib->tracks[id].item;
        const char *title = item->name[0] ? item->name : item->id;
        if (search_match(terms, terms_count, title, item->artist, item->album_name))
            lib->search_hits[found++] = (struct library_hit){ SONGS, id };
    }
    lib->search_count = found;
    strcpy(lib->search_query, query);
    return 0;
}

int library_search_reply(struct library *lib, const char *query, char *out, size_t size) {
    int offset, count;
    if (number(&query, 0, &offset) || number(&query, 1, &count)) return snprintf(out, size, "0 %d", lib->revision);
    while (*query == ' ') query++;
    if (strlen(query) > LIBRARY_SEARCH_BYTES) return snprintf(out, size, "0 %d", lib->revision);
    char normalized[LIBRARY_SEARCH_BYTES + 1];
    normalize(query, normalized, sizeof normalized);
    if (!normalized[0] || cache_search(lib, normalized)) return snprintf(out, size, "0 %d", lib->revision);
    int written = snprintf(out, size, "%d %d", lib->search_count, lib->revision);
    if (written < 0 || (size_t)written >= size) return written;
    int rows = count < 12 ? count : 12;
    for (int i = 0; i < rows && offset < lib->search_count; i++, offset++) {
        struct library_hit hit = lib->search_hits[offset];
        if (hit.kind == SONGS) {
            if (song_row(lib, SONGS, hit.id, out, size, &written)) break;
        } else if (group_row(lib, hit.kind, hit.id, hit.kind == ARTISTS ? 'a' : 'g', out, size, &written)) {
            break;
        }
    }
    return written;
}
