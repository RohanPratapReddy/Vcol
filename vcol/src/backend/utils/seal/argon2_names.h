/* utils/seal/argon2_names.h: other names for Argon2 and its BLAKE2b (argon2/), which stay as they came. Only libs.c includes this file: once before the library, and once
 * after it with VSL_ARGON2_NAMES_END, which takes the names back. The functions are called vsl_argon2_ctx and so on, so a libargon2 of the system in the same program
 * is no clash; `block` is the name of a function of write/encode.c. */
#ifndef VSL_ARGON2_NAMES_END
#define argon2_type2string vsl_argon2_type2string
#define argon2_ctx vsl_argon2_ctx
#define argon2_hash vsl_argon2_hash
#define argon2i_hash_encoded vsl_argon2i_hash_encoded
#define argon2i_hash_raw vsl_argon2i_hash_raw
#define argon2d_hash_encoded vsl_argon2d_hash_encoded
#define argon2d_hash_raw vsl_argon2d_hash_raw
#define argon2id_hash_encoded vsl_argon2id_hash_encoded
#define argon2id_hash_raw vsl_argon2id_hash_raw
#define argon2_verify vsl_argon2_verify
#define argon2i_verify vsl_argon2i_verify
#define argon2d_verify vsl_argon2d_verify
#define argon2id_verify vsl_argon2id_verify
#define argon2d_ctx vsl_argon2d_ctx
#define argon2i_ctx vsl_argon2i_ctx
#define argon2id_ctx vsl_argon2id_ctx
#define argon2_verify_ctx vsl_argon2_verify_ctx
#define argon2d_verify_ctx vsl_argon2d_verify_ctx
#define argon2i_verify_ctx vsl_argon2i_verify_ctx
#define argon2id_verify_ctx vsl_argon2id_verify_ctx
#define argon2_error_message vsl_argon2_error_message
#define argon2_encodedlen vsl_argon2_encodedlen
#define argon2_compare vsl_argon2_compare
#define argon2_thread_create vsl_argon2_thread_create
#define argon2_thread_join vsl_argon2_thread_join
#define argon2_thread_exit vsl_argon2_thread_exit
#define block vsl_block
#define init_block_value vsl_init_block_value
#define copy_block vsl_copy_block
#define xor_block vsl_xor_block
#define load_block vsl_load_block
#define store_block vsl_store_block
#define allocate_memory vsl_allocate_memory
#define free_memory vsl_free_memory
#define secure_wipe_memory vsl_secure_wipe_memory
#define clear_internal_memory vsl_clear_internal_memory
#define FLAG_clear_internal_memory vsl_FLAG_clear_internal_memory
#define finalize vsl_finalize
#define index_alpha vsl_index_alpha
#define fill_memory_blocks_st vsl_fill_memory_blocks_st
#define fill_memory_blocks_mt vsl_fill_memory_blocks_mt
#define fill_memory_blocks vsl_fill_memory_blocks
#define fill_segment_thr vsl_fill_segment_thr
#define fill_segment vsl_fill_segment
#define fill_block vsl_fill_block
#define fill_first_blocks vsl_fill_first_blocks
#define next_addresses vsl_next_addresses
#define validate_inputs vsl_validate_inputs
#define initial_hash vsl_initial_hash
#define initialize vsl_initialize
#define b64_byte_to_char vsl_b64_byte_to_char
#define b64_char_to_byte vsl_b64_char_to_byte
#define to_base64 vsl_to_base64
#define from_base64 vsl_from_base64
#define decode_decimal vsl_decode_decimal
#define decode_string vsl_decode_string
#define encode_string vsl_encode_string
#define b64len vsl_b64len
#define numlen vsl_numlen
#define blake2b vsl_blake2b
#define blake2b_init vsl_blake2b_init
#define blake2b_init0 vsl_blake2b_init0
#define blake2b_init_key vsl_blake2b_init_key
#define blake2b_init_param vsl_blake2b_init_param
#define blake2b_update vsl_blake2b_update
#define blake2b_final vsl_blake2b_final
#define blake2b_long vsl_blake2b_long
#define blake2b_compress vsl_blake2b_compress
#define blake2b_set_lastnode vsl_blake2b_set_lastnode
#define blake2b_set_lastblock vsl_blake2b_set_lastblock
#define blake2b_increment_counter vsl_blake2b_increment_counter
#define blake2b_invalidate_state vsl_blake2b_invalidate_state
#define blake2b_IV vsl_blake2b_IV
#define blake2b_sigma vsl_blake2b_sigma
#define load32 vsl_load32
#define load64 vsl_load64
#define load48 vsl_load48
#define store32 vsl_store32
#define store64 vsl_store64
#define store48 vsl_store48
#define rotr32 vsl_rotr32
#define rotr64 vsl_rotr64
#define fBlaMka vsl_fBlaMka
#else
#undef argon2_type2string
#undef argon2_ctx
#undef argon2_hash
#undef argon2i_hash_encoded
#undef argon2i_hash_raw
#undef argon2d_hash_encoded
#undef argon2d_hash_raw
#undef argon2id_hash_encoded
#undef argon2id_hash_raw
#undef argon2_verify
#undef argon2i_verify
#undef argon2d_verify
#undef argon2id_verify
#undef argon2d_ctx
#undef argon2i_ctx
#undef argon2id_ctx
#undef argon2_verify_ctx
#undef argon2d_verify_ctx
#undef argon2i_verify_ctx
#undef argon2id_verify_ctx
#undef argon2_error_message
#undef argon2_encodedlen
#undef argon2_compare
#undef argon2_thread_create
#undef argon2_thread_join
#undef argon2_thread_exit
#undef block
#undef init_block_value
#undef copy_block
#undef xor_block
#undef load_block
#undef store_block
#undef allocate_memory
#undef free_memory
#undef secure_wipe_memory
#undef clear_internal_memory
#undef FLAG_clear_internal_memory
#undef finalize
#undef index_alpha
#undef fill_memory_blocks_st
#undef fill_memory_blocks_mt
#undef fill_memory_blocks
#undef fill_segment_thr
#undef fill_segment
#undef fill_block
#undef fill_first_blocks
#undef next_addresses
#undef validate_inputs
#undef initial_hash
#undef initialize
#undef b64_byte_to_char
#undef b64_char_to_byte
#undef to_base64
#undef from_base64
#undef decode_decimal
#undef decode_string
#undef encode_string
#undef b64len
#undef numlen
#undef blake2b
#undef blake2b_init
#undef blake2b_init0
#undef blake2b_init_key
#undef blake2b_init_param
#undef blake2b_update
#undef blake2b_final
#undef blake2b_long
#undef blake2b_compress
#undef blake2b_set_lastnode
#undef blake2b_set_lastblock
#undef blake2b_increment_counter
#undef blake2b_invalidate_state
#undef blake2b_IV
#undef blake2b_sigma
#undef load32
#undef load64
#undef load48
#undef store32
#undef store64
#undef store48
#undef rotr32
#undef rotr64
#undef fBlaMka
/* macros that the library leaves behind */
#undef G
#undef BLAKE2_ROUND_NOMSG
#undef EQ
#undef GT
#undef GE
#undef LT
#undef LE
#undef CONST_CAST
#undef VC_GE_2005
#undef GCC_VERSION
#undef NOT_OPTIMIZED
#undef HAVE_EXPLICIT_BZERO
#undef BLAKE2_INLINE
#undef NATIVE_LITTLE_ENDIAN
#endif
