/*
 * reverse_file.c – Cross-platform compatible version using DeferAllocator framework
 * Compile: clang -std=c11 -Wall -Wextra -o reverse_file reverse_file.c
 * Run: ./reverse_file input.txt output.txt
 */

// Suppress MSVC deprecation warnings for fopen, strncpy, etc.
#define _CRT_SECURE_NO_WARNINGS 1

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <stdint.h>

/* =====================  DeferAllocator Framework ===================== */

// ---------- Resource cleanup table (X-macro definition) ----------
#define RESOURCE_CLEANUP_TABLE \
    X(FILE*, fclose)          \
    X(char*,  free)

// ---------- DeferAllocator structure ----------
typedef struct {
    void**  slots;       // stores registered pointers
    size_t* sizes;       // stores allocation sizes (currently unused)
    size_t  count;       // number of currently registered resources
    size_t  capacity;    // capacity
} DeferAllocator;

// ---------- Core API ----------
static DeferAllocator* defer_allocator_create(size_t capacity) {
    DeferAllocator* da = (DeferAllocator*)malloc(sizeof(DeferAllocator));
    if (!da) return NULL;
    da->slots    = (void**)calloc(capacity, sizeof(void*));
    da->sizes    = (size_t*)calloc(capacity, sizeof(size_t));
    if (!da->slots || !da->sizes) {
        free(da->slots);
        free(da->sizes);
        free(da);
        return NULL;
    }
    da->count    = 0;
    da->capacity = capacity;
    return da;
}

static void defer_run_cleanups(DeferAllocator* da) {
    if (!da) return;
    // Reverse cleanup (LIFO)
    for (size_t i = da->count; i > 0; --i) {
        size_t idx = i - 1;
        void* ptr = da->slots[idx];
        if (ptr) {
            // Call the appropriate cleanup function stored in sizes
            void (*cleaner)(void*) = (void (*)(void*))da->sizes[idx];
            cleaner(ptr);
            da->slots[idx] = NULL;
        }
    }
    da->count = 0;
}

static void defer_allocator_destroy(DeferAllocator* da) {
    if (!da) return;
    defer_run_cleanups(da);
    free(da->slots);
    free(da->sizes);
    free(da);
}

// Register a resource along with its cleanup function
static void defer_register(DeferAllocator* da, void* ptr, void (*cleaner)(void*)) {
    if (da->count >= da->capacity) {
        // Expand capacity (simple implementation)
        size_t new_cap = da->capacity * 2;
        void** new_slots = (void**)realloc(da->slots, new_cap * sizeof(void*));
        size_t* new_sizes = (size_t*)realloc(da->sizes, new_cap * sizeof(size_t));
        if (!new_slots || !new_sizes) {
            // On failure, keep as is (ignored for demo)
            return;
        }
        da->slots    = new_slots;
        da->sizes    = new_sizes;
        da->capacity = new_cap;
    }
    da->slots[da->count] = ptr;
    // Store cleanup function pointer in sizes array (cast to uintptr_t for safety)
    da->sizes[da->count] = (size_t)(uintptr_t)cleaner;
    da->count++;
}

// Allocate memory and automatically register it (cleanup = free)
static void* defer_alloc(DeferAllocator* da, size_t size, size_t alignment) {
    // Simple aligned allocation
    void* ptr = malloc(size + alignment - 1);
    if (!ptr) return NULL;
    uintptr_t addr = (uintptr_t)ptr;
    uintptr_t aligned = (addr + (alignment - 1)) & ~(uintptr_t)(alignment - 1);
    void* aligned_ptr = (void*)aligned;
    defer_register(da, aligned_ptr, free);
    return aligned_ptr;
}

// Register a file resource (cleanup = fclose)
static void defer_register_file(DeferAllocator* da, FILE* fp) {
    defer_register(da, fp, (void (*)(void*))fclose);
}

// ---------- Automatic cleanup macros ----------
#define DA_SCOPE_GUARD __attribute__((cleanup(da_scope_cleanup)))
static inline void da_scope_cleanup(DeferAllocator** da) {
    if (*da) defer_allocator_destroy(*da);
}

#define DA_CREATE(name, cap) \
    DA_SCOPE_GUARD DeferAllocator* name = defer_allocator_create(cap)

/* ===================== Tool Main ===================== */

// Reverse a string in place
static void reverse_string(char* str, size_t len) {
    for (size_t i = 0; i < len / 2; ++i) {
        char tmp = str[i];
        str[i] = str[len - 1 - i];
        str[len - 1 - i] = tmp;
    }
}

int main(int argc, char* argv[]) {
    if (argc != 3) {
        fprintf(stderr, "Usage: %s <input file> <output file>\n", argv[0]);
        return 1;
    }

    const char* in_filename  = argv[1];
    const char* out_filename = argv[2];

    // Create DeferAllocator (capacity 8 is enough)
    DA_CREATE(da, 8);
    if (!da) {
        fprintf(stderr, "Failed to create allocator\n");
        return 1;
    }

    // Open input file
    FILE* fin = fopen(in_filename, "r");
    if (!fin) {
        perror("Failed to open input file");
        return 1;
    }
    defer_register_file(da, fin);

    // Open output file
    FILE* fout = fopen(out_filename, "w");
    if (!fout) {
        perror("Failed to open output file");
        return 1;
    }
    defer_register_file(da, fout);

    // Read line by line using standard fgets (no dependency on POSIX getline)
    char line[4096]; // assume each line does not exceed 4095 characters
    while (fgets(line, sizeof(line), fin)) {
        size_t len = strlen(line);
        // Remove trailing newline
        if (len > 0 && line[len-1] == '\n') {
            line[--len] = '\0';
        }
        // Also remove carriage return (Windows \r\n)
        if (len > 0 && line[len-1] == '\r') {
            line[--len] = '\0';
        }

        // Allocate memory for the reversed line
        char* reversed = (char*)defer_alloc(da, len + 1, 1);
        if (!reversed) {
            fprintf(stderr, "Memory allocation failed\n");
            return 1;
        }
        // Copy and reverse
        memcpy(reversed, line, len);
        reversed[len] = '\0';
        reverse_string(reversed, len);

        // Write to output file
        if (fprintf(fout, "%s\n", reversed) < 0) {
            perror("Failed to write to output file");
            return 1;
        }
    }

    // When the function returns, da is automatically destroyed,
    // triggering defer_run_cleanups.
    // Cleanup order: fout -> fin (last registered first cleaned)
    printf("Successfully processed file: %s -> %s\n", in_filename, out_filename);
    return 0;
}