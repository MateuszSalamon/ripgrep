#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <getopt.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include "regex_engine.h"

#define PATH_CAP 4096

typedef struct {
    Regex regex;
    bool show_line_number;
    bool ignore_case;
    bool invert_match;
    bool list_files;
    bool count_matches;
    bool include_hidden;
    const char *glob;
    bool matched_any;
    bool had_error;
    bool show_filename;
} Options;

static void usage(FILE *out) {
    fprintf(out,
        "Usage: crg [OPTIONS] PATTERN [PATH ...]\n"
        "Search files recursively using the crg C regex engine.\n\n"
        "Options:\n"
        "  -n, --line-number   Print line numbers\n"
        "  -i, --ignore-case    Case-insensitive matching\n"
        "  -v, --invert-match   Select non-matching lines\n"
        "  -l, --files-with-matches  Print matching files only\n"
        "  -c, --count          Print matching line count per file\n"
        "  -g, --glob GLOB      Search matching paths only\n"
        "      --hidden         Include hidden entries\n"
        "  -h, --help           Show this help\n");
}

static bool is_hidden_name(const char *name) {
    return name[0] == '.' && strcmp(name, ".") != 0 && strcmp(name, "..") != 0;
}

static bool path_matches_glob(const char *path, const char *pattern) {
    if (!pattern) return true;
    if (fnmatch(pattern, path, FNM_PATHNAME) == 0) return true;
    const char *base = strrchr(path, '/');
    return fnmatch(pattern, base ? base + 1 : path, 0) == 0;
}

static bool line_matches(Options *opts, const char *line) {
    bool found = regex_search(&opts->regex, (const unsigned char *)line, strlen(line), NULL);
    return opts->invert_match ? !found : found;
}

static void report_error(Options *opts, const char *path) {
    fprintf(stderr, "crg: %s: %s\n", path, strerror(errno));
    opts->had_error = true;
}

static void search_file(Options *opts, const char *path, FILE *stream, bool close_stream) {
    if (!path_matches_glob(path, opts->glob)) {
        if (close_stream) fclose(stream);
        return;
    }
    char *line = NULL;
    size_t capacity = 0;
    ssize_t length;
    size_t line_number = 0, match_count = 0;
    bool file_has_match = false;

    while ((length = getline(&line, &capacity, stream)) != -1) {
        (void)length;
        ++line_number;
        if (!line_matches(opts, line)) continue;
        file_has_match = true;
        opts->matched_any = true;
        ++match_count;
        if (opts->list_files) break;
        if (!opts->count_matches) {
            if (opts->show_filename) printf("%s:", path);
            if (opts->show_line_number) printf("%zu:", line_number);
            fputs(line, stdout);
            if (line[0] == '\0' || line[strlen(line) - 1] != '\n') putchar('\n');
        }
    }
    if (ferror(stream)) {
        errno = EIO;
        report_error(opts, path);
    }
    if (opts->list_files && file_has_match) printf("%s\n", path);
    if (opts->count_matches) {
        if (opts->show_filename) printf("%s:", path);
        printf("%zu\n", match_count);
    }
    free(line);
    if (close_stream && fclose(stream) != 0) report_error(opts, path);
}

static void walk_path(Options *opts, const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) { report_error(opts, path); return; }
    if (S_ISLNK(st.st_mode)) return;
    if (S_ISDIR(st.st_mode)) {
        DIR *dir = opendir(path);
        if (!dir) { report_error(opts, path); return; }
        struct dirent *entry;
        while ((entry = readdir(dir)) != NULL) {
            if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
            if (!opts->include_hidden && is_hidden_name(entry->d_name)) continue;
            char child[PATH_CAP];
            int written = snprintf(child, sizeof(child), "%s%s%s", path,
                                   path[strlen(path) - 1] == '/' ? "" : "/", entry->d_name);
            if (written < 0 || (size_t)written >= sizeof(child)) {
                fprintf(stderr, "crg: path too long: %s/%s\n", path, entry->d_name);
                opts->had_error = true;
            } else walk_path(opts, child);
        }
        if (closedir(dir) != 0) report_error(opts, path);
    } else if (S_ISREG(st.st_mode)) {
        FILE *file = fopen(path, "r");
        if (!file) { report_error(opts, path); return; }
        search_file(opts, path, file, true);
    }
}

int main(int argc, char **argv) {
    Options opts = {0};
    static const struct option long_options[] = {
        {"line-number", no_argument, NULL, 'n'}, {"ignore-case", no_argument, NULL, 'i'},
        {"invert-match", no_argument, NULL, 'v'}, {"files-with-matches", no_argument, NULL, 'l'},
        {"count", no_argument, NULL, 'c'}, {"glob", required_argument, NULL, 'g'},
        {"hidden", no_argument, NULL, 1000}, {"help", no_argument, NULL, 'h'}, {NULL,0,NULL,0}
    };
    int option;
    while ((option = getopt_long(argc, argv, "nivlcg:h", long_options, NULL)) != -1) {
        switch (option) {
            case 'n': opts.show_line_number = true; break;
            case 'i': opts.ignore_case = true; break;
            case 'v': opts.invert_match = true; break;
            case 'l': opts.list_files = true; break;
            case 'c': opts.count_matches = true; break;
            case 'g': opts.glob = optarg; break;
            case 1000: opts.include_hidden = true; break;
            case 'h': usage(stdout); return 0;
            default: usage(stderr); return 2;
        }
    }
    if (optind >= argc) { usage(stderr); return 2; }

    const char *pattern = argv[optind++];
    if (!regex_compile(&opts.regex, (const unsigned char *)pattern, strlen(pattern), opts.ignore_case)) {
        fprintf(stderr, "crg: invalid pattern: %s\n", regex_error_message(&opts.regex));
        return 2;
    }

    int path_count = argc - optind;
    if (!path_count) {
        opts.show_filename = false;
        search_file(&opts, "(standard input)", stdin, false);
    } else {
        opts.show_filename = path_count > 1;
        for (int i = optind; i < argc; ++i) {
            if (!strcmp(argv[i], "-")) search_file(&opts, "(standard input)", stdin, false);
            else {
                struct stat st;
                if (!lstat(argv[i], &st) && S_ISDIR(st.st_mode)) opts.show_filename = true;
                walk_path(&opts, argv[i]);
            }
        }
    }
    regex_free(&opts.regex);
    if (opts.had_error) return 2;
    return opts.matched_any ? 0 : 1;
}
