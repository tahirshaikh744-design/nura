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

static void *arena_alloc(BenchArena *a, size_t bytes) {
    size_t align = sizeof(BenchMaxAlign);
    size_t req = (bytes == 0u) ? align : bytes;
    size_t aligned = ((req + align - 1u) / align) * align;
    BenchArenaChunk *c = (a->current != NULL) ? a->current : a->head;
    size_t cap;
    void *ptr;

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

typedef struct TreeNode {
    int64_t val;
    struct TreeNode *left;
    struct TreeNode *right;
} TreeNode;

static TreeNode *build_tree_malloc(int32_t depth, int64_t val) {
    TreeNode *node = (TreeNode *)calloc(1u, sizeof(TreeNode));
    if (node == NULL) {
        fprintf(stderr, "panic: malloc out of memory\n");
        exit(1);
    }
    node->val = val;
    if (depth > 0) {
        node->left = build_tree_malloc(depth - 1, val * 2);
        node->right = build_tree_malloc(depth - 1, val * 2 + 1);
    } else {
        node->left = NULL;
        node->right = NULL;
    }
    return node;
}

static void free_tree_malloc(TreeNode *node) {
    if (node == NULL) {
        return;
    }
    free_tree_malloc(node->left);
    free_tree_malloc(node->right);
    free(node);
}

static TreeNode *build_tree_arena(BenchArena *a, int32_t depth, int64_t val) {
    TreeNode *node = (TreeNode *)arena_alloc(a, sizeof(TreeNode));
    node->val = val;
    if (depth > 0) {
        node->left = build_tree_arena(a, depth - 1, val * 2);
        node->right = build_tree_arena(a, depth - 1, val * 2 + 1);
    } else {
        node->left = NULL;
        node->right = NULL;
    }
    return node;
}

static int64_t check_tree(const TreeNode *node) {
    if (node == NULL) {
        return 0;
    }
    return node->val + check_tree(node->left) + check_tree(node->right);
}

int main(int argc, char **argv) {
    const int32_t depth = 15;
    const int32_t iterations = 30;
    bool use_arena = (argc > 1 && strcmp(argv[1], "arena") == 0);
    int64_t total_checksum = 0;
    int32_t iter;

    for (iter = 0; iter < iterations; iter++) {
        if (use_arena) {
            BenchArena tree_mem;
            TreeNode *root;
            arena_init(&tree_mem);
            root = build_tree_arena(&tree_mem, depth, (int64_t)iter + 1);
            total_checksum += check_tree(root);
            arena_destroy(&tree_mem);
        } else {
            TreeNode *root = build_tree_malloc(depth, (int64_t)iter + 1);
            total_checksum += check_tree(root);
            free_tree_malloc(root);
        }
    }

    printf("checksum=%lld\n", (long long)total_checksum);
    printf("iterations=%d\n", (int)iterations);
    return 0;
}
