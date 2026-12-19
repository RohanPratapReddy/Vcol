/* Flat entry points over the two GS-RVQ codecs for the Python wrapper (vcol/gsrvq.py): plain pointers and integers only,
 * so no codec struct is mirrored outside C. Archives are byte buffers in memory. Status 0 = ok, anything else is the codec's code. */
#include <stdlib.h>
#include <string.h>
#include "gs_rvq.h"
#include "gs_rvq_t.h"

#define API __attribute__((visibility("default")))
#define VGS_BAD (-100)

API void vgs_free(void *p) { free(p); }

/* frames: seq_len tensors of shape[rank], contiguous. lossless 1 = bit exact; else tau = RMSE stop floor (<= 0: codec default) */
API int vgs_tensor_encode(const void *data, size_t nbytes, int dtype, int rank, const uint64_t *shape, uint32_t seq_len,
                          int lossless, float tau, int level, uint8_t **out, size_t *out_len) {
    size_t n = gsrvt_dtype_size((uint8_t)dtype);
    if (!data || !shape || !out || !out_len || n == 0 || rank < 1 || rank > GSRVT_MAX_RANK || seq_len == 0) return VGS_BAD;
    for (int d = 0; d < rank; d++)
        if (shape[d] == 0 || __builtin_mul_overflow(n, (size_t)shape[d], &n)) return VGS_BAD;
    if (__builtin_mul_overflow(n, (size_t)seq_len, &n) || n != nbytes) return VGS_BAD;
    GSRVTConfig cfg;
    gsrvt_default_config(&cfg, (uint8_t)dtype, (uint8_t)rank, shape);
    cfg.lossless_mode = lossless != 0;
    if (lossless) cfg.tau_stop = 0.0f;
    else if (tau > 0) cfg.tau_stop = tau;
    if (level > 0) cfg.zstd_level = (uint8_t)(level > 19 ? 19 : level);
    return gsrvt_write_memory(data, nbytes, seq_len, (uint8_t)dtype, (uint8_t)rank, shape, &cfg, NULL, out, out_len);
}

API int vgs_tensor_info(const uint8_t *buf, size_t len, int *dtype, int *rank, uint64_t *shape8, uint32_t *seq_len) {
    GSRVTReader *r = NULL;
    GSRVTInfo info;
    int rc = gsrvt_open_memory(buf, len, &r);
    if (rc != GSRVT_OK) return rc;
    rc = gsrvt_get_info(r, &info);
    if (rc == GSRVT_OK) {
        *dtype = info.dtype; *rank = info.rank; *seq_len = info.seq_len;
        for (int d = 0; d < GSRVT_MAX_RANK && d < 8; d++) shape8[d] = d < info.rank ? info.shape[d] : 0;
    }
    gsrvt_close(r);
    return rc;
}

API int vgs_tensor_decode(const uint8_t *buf, size_t len, void *out, size_t out_nbytes) {
    GSRVTReader *r = NULL;
    GSRVTInfo info;
    int rc = gsrvt_open_memory(buf, len, &r);
    if (rc != GSRVT_OK) return rc;
    rc = gsrvt_get_info(r, &info);
    if (rc == GSRVT_OK && (info.seq_len == 0 || out_nbytes % info.seq_len)) rc = VGS_BAD;
    for (uint32_t s = 0; rc == GSRVT_OK && s < info.seq_len; s++)
        rc = gsrvt_read_step(r, s, (uint8_t *)out + s * (out_nbytes / info.seq_len), out_nbytes / info.seq_len);
    gsrvt_close(r);
    return rc;
}

/* n images of 8 bit samples, height x width x channels (1 or 3). tau = pixel RMSE stop (<= 0: codec default) */
API int vgs_image_encode(const uint8_t *const *imgs, const uint32_t *w, const uint32_t *h, uint32_t n, int channels,
                         int lossless, float tau, int level, uint8_t **out, size_t *out_len) {
    GSRVQConfig cfg;
    gs_rvq_default_config(&cfg);
    cfg.channels = channels;
    cfg.lossless_mode = lossless != 0;
    if (channels == 1) cfg.chroma_420 = 0;
    if (tau > 0) { cfg.tau_stop = tau; cfg.tau_stop_chroma = tau; }
    if (level > 0) cfg.zstd_level = level > 19 ? 19 : level;
    return gs_rvq_encode_archive(out, out_len, &cfg, imgs, w, h, n, 0, NULL);
}

API int vgs_image_count(const uint8_t *buf, size_t len, uint64_t *n) {
    GSRVQDataset *ds = NULL;
    int rc = gs_rvq_dataset_open_memory(buf, len, &ds);
    if (rc != GSRVQ_OK) return rc;
    *n = gs_rvq_dataset_num_images(ds);
    gs_rvq_dataset_close(ds);
    return 0;
}

/* a handle, so the models of an archive are expanded once for many images; buf must outlive it */
API int vgs_image_open(const uint8_t *buf, size_t len, GSRVQDataset **out) { return gs_rvq_dataset_open_memory(buf, len, out); }
API void vgs_image_close(GSRVQDataset *ds) { gs_rvq_dataset_close(ds); }

API int vgs_image_info(const GSRVQDataset *ds, uint64_t idx, uint32_t *w, uint32_t *h, uint32_t *c) {
    GSRVQImageInfo info;
    int rc = gs_rvq_dataset_get_info(ds, idx, &info);
    if (rc != GSRVQ_OK) return rc;
    *w = info.width; *h = info.height; *c = info.channels;
    return 0;
}

API int vgs_image_read(const GSRVQDataset *ds, uint64_t idx, uint8_t *out, size_t n) { return gs_rvq_dataset_read_image(ds, idx, out, n); }
