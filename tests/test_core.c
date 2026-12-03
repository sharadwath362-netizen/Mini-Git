#include "commands.h"
#include "common.h"
#include "dag.h"
#include "hashtable.h"
#include "index.h"
#include "json_export.h"
#include "refs.h"
#include "sha256.h"
#include "store.h"
#include "tree.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ASSERT_TRUE(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

#define ASSERT_EQ_STR(a, b) do { \
    if (strcmp((a), (b)) != 0) { \
        fprintf(stderr, "FAIL %s:%d: '%s' != '%s'\n", __FILE__, __LINE__, (a), (b)); \
        exit(1); \
    } \
} while (0)

static void test_sha256_vectors(void) {
    char hex[MG_HASH_STR_SIZE];

    mg_sha256_bytes("", 0, hex);
    ASSERT_EQ_STR(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");

    mg_sha256_bytes("abc", 3, hex);
    ASSERT_EQ_STR(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    const char *v3 = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    mg_sha256_bytes(v3, strlen(v3), hex);
    ASSERT_EQ_STR(hex, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");

    printf("[PASS] test_sha256_vectors\n");
}

static void test_hashtable(void) {
    MgHashTable ht;
    ASSERT_TRUE(mg_ht_init(&ht, 4, free));

    char key[32], val[32];
    for (int i = 0; i < 500; i++) {
        snprintf(key, sizeof(key), "key_%d", i);
        snprintf(val, sizeof(val), "val_%d", i);
        ASSERT_TRUE(mg_ht_set(&ht, key, mg_strdup(val), NULL));
    }
    ASSERT_TRUE(ht.count == 500);
    ASSERT_TRUE(ht.capacity >= 512);

    for (int i = 0; i < 500; i++) {
        snprintf(key, sizeof(key), "key_%d", i);
        snprintf(val, sizeof(val), "val_%d", i);
        const char *got = (const char *)mg_ht_get(&ht, key);
        ASSERT_TRUE(got != NULL);
        ASSERT_EQ_STR(got, val);
    }

    ASSERT_TRUE(mg_ht_set(&ht, "key_42", mg_strdup("updated_42"), NULL));
    ASSERT_EQ_STR((const char *)mg_ht_get(&ht, "key_42"), "updated_42");
    ASSERT_TRUE(ht.count == 500);

    ASSERT_TRUE(mg_ht_remove(&ht, "key_42"));
    ASSERT_TRUE(!mg_ht_contains(&ht, "key_42"));
    ASSERT_TRUE(ht.count == 499);

    mg_ht_free(&ht);
    printf("[PASS] test_hashtable\n");
}

static void test_repo_merkle_and_lca(void) {
    const char *repo = "tests/tmp_unit_repo";
    /* Clean up any leftover */
    system("rmdir /s /q tests\\tmp_unit_repo 2>nul");

    MgCmdResult res;
    mg_cmd_result_init(&res, "init");
    ASSERT_TRUE(mg_cmd_init(repo, &res) == MG_OK);
    mg_cmd_result_free(&res);

    /* Create files > 4KB to test streamed 4KB hashing */
    MgBuf big;
    mg_buf_init(&big);
    for (int i = 0; i < 5000; i++) mg_buf_append_char(&big, (char)('A' + (i % 26)));
    ASSERT_TRUE(mg_write_file_atomic("tests/tmp_unit_repo/big.txt", big.data, big.len) == MG_OK);
    mg_buf_free(&big);

    ASSERT_TRUE(mg_write_file_atomic("tests/tmp_unit_repo/src/a.txt", "hello v1\n", 9) == MG_OK);
    ASSERT_TRUE(mg_write_file_atomic("tests/tmp_unit_repo/src/b.txt", "shared\n", 7) == MG_OK);

    /* Add and commit c1 on main */
    const char *add_all[] = { "." };
    mg_cmd_result_init(&res, "add");
    ASSERT_TRUE(mg_cmd_add(repo, add_all, 1, &res) == MG_OK);
    mg_cmd_result_free(&res);

    mg_cmd_result_init(&res, "commit");
    ASSERT_TRUE(mg_cmd_commit(repo, "initial", "Alice", false, &res) == MG_OK);
    char c1[MG_HASH_STR_SIZE];
    memcpy(c1, res.commit_hash, MG_HASH_STR_SIZE);
    mg_cmd_result_free(&res);

    /* Create feature branch at c1 */
    mg_cmd_result_init(&res, "branch");
    ASSERT_TRUE(mg_cmd_branch_create(repo, "feature", &res) == MG_OK);
    mg_cmd_result_free(&res);

    /* Advance main: modify src/a.txt -> c2 */
    ASSERT_TRUE(mg_write_file_atomic("tests/tmp_unit_repo/src/a.txt", "hello main\n", 11) == MG_OK);
    mg_cmd_result_init(&res, "add");
    ASSERT_TRUE(mg_cmd_add(repo, add_all, 1, &res) == MG_OK);
    mg_cmd_result_free(&res);

    mg_cmd_result_init(&res, "commit");
    ASSERT_TRUE(mg_cmd_commit(repo, "main update", "Alice", false, &res) == MG_OK);
    char c2[MG_HASH_STR_SIZE];
    memcpy(c2, res.commit_hash, MG_HASH_STR_SIZE);
    mg_cmd_result_free(&res);

    /* Checkout feature -> verify src/a.txt reverted to v1 */
    mg_cmd_result_init(&res, "checkout");
    ASSERT_TRUE(mg_cmd_checkout(repo, "feature", false, &res) == MG_OK);
    mg_cmd_result_free(&res);

    uint8_t *fdata = NULL;
    size_t flen = 0;
    ASSERT_TRUE(mg_read_entire_file("tests/tmp_unit_repo/src/a.txt", &fdata, &flen) == MG_OK);
    ASSERT_EQ_STR((const char *)fdata, "hello v1\n");
    free(fdata);

    /* Add new file on feature -> c3 */
    ASSERT_TRUE(mg_write_file_atomic("tests/tmp_unit_repo/feat.txt", "feature work\n", 13) == MG_OK);
    mg_cmd_result_init(&res, "add");
    ASSERT_TRUE(mg_cmd_add(repo, add_all, 1, &res) == MG_OK);
    mg_cmd_result_free(&res);

    mg_cmd_result_init(&res, "commit");
    ASSERT_TRUE(mg_cmd_commit(repo, "feature commit", "Bob", false, &res) == MG_OK);
    char c3[MG_HASH_STR_SIZE];
    memcpy(c3, res.commit_hash, MG_HASH_STR_SIZE);
    mg_cmd_result_free(&res);

    /* Verify LCA(c2, c3) == c1 */
    MgCommitDAG dag;
    ASSERT_TRUE(mg_dag_init(&dag));
    ASSERT_TRUE(mg_dag_load_all(&dag, repo) == MG_OK);
    char lca[MG_HASH_STR_SIZE];
    ASSERT_TRUE(mg_dag_find_lca(&dag, c2, c3, lca) == MG_OK);
    ASSERT_EQ_STR(lca, c1);
    mg_dag_free(&dag);

    /* Checkout main and merge feature -> 2-parent merge commit */
    mg_cmd_result_init(&res, "checkout");
    ASSERT_TRUE(mg_cmd_checkout(repo, "main", false, &res) == MG_OK);
    mg_cmd_result_free(&res);

    mg_cmd_result_init(&res, "merge");
    ASSERT_TRUE(mg_cmd_merge(repo, "feature", "Alice", &res) == MG_OK);
    ASSERT_EQ_STR(res.lca_hash, c1);
    char c_merge[MG_HASH_STR_SIZE];
    memcpy(c_merge, res.commit_hash, MG_HASH_STR_SIZE);
    mg_cmd_result_free(&res);

    /* Verify merge commit has 2 parents and both files exist */
    MgCommit *mc = NULL;
    ASSERT_TRUE(mg_commit_read(repo, c_merge, &mc) == MG_OK);
    ASSERT_TRUE(mc->parent_count == 2);
    ASSERT_EQ_STR(mc->parents[0], c2);
    ASSERT_EQ_STR(mc->parents[1], c3);
    mg_commit_free(mc);

    ASSERT_TRUE(mg_file_exists("tests/tmp_unit_repo/feat.txt"));
    ASSERT_TRUE(mg_read_entire_file("tests/tmp_unit_repo/src/a.txt", &fdata, &flen) == MG_OK);
    ASSERT_EQ_STR((const char *)fdata, "hello main\n");
    free(fdata);

    /* Verify JSON export succeeds and contains expected keys */
    MgBuf jb;
    mg_buf_init(&jb);
    ASSERT_TRUE(mg_export_repo_json(repo, NULL, &jb) == MG_OK);
    ASSERT_TRUE(strstr((const char *)jb.data, "\"repo_initialized\": true") != NULL);
    ASSERT_TRUE(strstr((const char *)jb.data, "\"commits\":") != NULL);
    ASSERT_TRUE(strstr((const char *)jb.data, "\"trees\":") != NULL);
    ASSERT_TRUE(strstr((const char *)jb.data, "\"blobs\":") != NULL);
    mg_buf_free(&jb);

    system("rmdir /s /q tests\\tmp_unit_repo 2>nul");
    printf("[PASS] test_repo_merkle_and_lca\n");
}

int main(void) {
    test_sha256_vectors();
    test_hashtable();
    test_repo_merkle_and_lca();
    printf("All unit tests passed!\n");
    return 0;
}
