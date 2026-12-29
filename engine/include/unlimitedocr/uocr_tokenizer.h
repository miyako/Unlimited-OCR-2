#ifndef UOCR_TOKENIZER_H
#define UOCR_TOKENIZER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct UocrTokenizer UocrTokenizer;

/* path is a UTF-8 path to tokenizer.json. On success returns 0 and sets *out.
 * On failure returns nonzero and writes a UTF-8 message into err (err_len
 * includes the terminating NUL; may be NULL/0). */
int uocr_tok_open(const char *path, UocrTokenizer **out,
                  char *err, size_t err_len);
void uocr_tok_close(UocrTokenizer *tok);

/* Encodes text (UTF-8). On success returns 0, sets *out_ids to a malloc'd
 * int32 array and *out_len to its length. Free with uocr_tok_free_ids.
 * add_special_tokens mirrors the HF tokenizers flag. */
int uocr_tok_encode(UocrTokenizer *tok, const char *text,
                    int add_special_tokens, int32_t **out_ids, int64_t *out_len,
                    char *err, size_t err_len);

/* Decodes token ids. On success returns 0 and sets *out_text to a malloc'd
 * NUL-terminated UTF-8 string. Free with uocr_tok_free_string. */
int uocr_tok_decode(UocrTokenizer *tok, const int32_t *ids, int64_t n_ids,
                    int skip_special_tokens, char **out_text,
                    char *err, size_t err_len);

/* Returns the token id or -1 when the token is unknown. */
int64_t uocr_tok_token_to_id(UocrTokenizer *tok, const char *token);

uint64_t uocr_tok_vocab_size(UocrTokenizer *tok, int with_added_tokens);

void uocr_tok_free_ids(int32_t *ptr, int64_t len);
void uocr_tok_free_string(char *ptr);

#ifdef __cplusplus
}
#endif

#endif /* UOCR_TOKENIZER_H */
