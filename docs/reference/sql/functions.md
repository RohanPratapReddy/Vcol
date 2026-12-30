# Functions

Every function, by group.

> **Status:** draft for version 0.0.0. Names and numbers of arguments were read from the source of this version; most functions were not tried one by one for this page.

802 functions can be used in SQL, besides aggregates, windows and table functions. Behind each name stands how many arguments it takes: `1`, `1-3`, or `1+` for one and more.

SQL functions return `NULL` when an argument is `NULL`, unless they are about `NULL`. Wrong values are errors.

Sheets and the `CALC` steps of programs have another set, with names as in spreadsheets: [functions of formulas](formulas.md). They cannot be called in SQL.

## Mathematics

| | Functions |
|---|---|
| Numbers | `abs` 1, `sign` 1, `round` 1-2, `floor` 1, `ceil` 1, `ceiling` 1, `trunc` 1-2, `truncate` 2, `sqrt` 1, `exp` 1, `ln` 1, `log10` 1, `power` 2, `pow` 2, `log2` 1, `mod` 2, `cbrt` 1, `log` 1-2, `random` 0, `gcd` 2, `lcm` 2, `factorial` 1, `div` 2, `width_bucket` 4 |
| Angles | `sin` 1, `cos` 1, `tan` 1, `atan2` 2, `asin` 1, `acos` 1, `atan` 1, `sinh` 1, `cosh` 1, `tanh` 1, `asinh` 1, `acosh` 1, `atanh` 1, `degrees` 1, `radians` 1, `pi` 0, `cot` 1 |
| Bits | `bit_count` 1, `bitand` 2, `bitor` 2, `bitxor` 2, `shift_left` 2, `shift_right` 2, `bitnot` 1 |
| Fractions | `fraction` 1-2, `fraction_num` 1, `fraction_den` 1, `fraction_to_float` 1, `fraction_add` 2, `fraction_sub` 2, `fraction_mul` 2, `fraction_div` 2 |
| Complex numbers | `complex` 1-2, `complex_polar` 2, `complex_re` 1, `complex_im` 1, `complex_abs` 1, `complex_arg` 1, `complex_conj` 1, `complex_exp` 1, `complex_log` 1, `complex_sqrt` 1, `complex_sin` 1, `complex_cos` 1, `complex_pow` 2 |
| Curves and polynomials | `curve_trapezoid` 1-3, `curve_simpson` 1-3, `curve_cumtrapz` 1-3, `curve_gradient` 1-3, `curve_interp` 3, `curve_spline` 3-4, `curve_pchip` 3, `poly_fit` 3, `poly_val` 2, `poly_roots` 1, `poly_from_roots` 1, `poly_derive` 1-2, `poly_integrate` 1-2, `poly_divide` 2 |

## Text

| | Functions |
|---|---|
| Text | `lower` 1, `lcase` 1, `upper` 1, `ucase` 1, `length` 1, `char_length` 1, `character_length` 1, `octet_length` 1, `substr` 2-3, `substring` 2-3, `left` 2, `right` 2, `ltrim` 1-2, `rtrim` 1-2, `trim` 1-2, `btrim` 1-2, `replace` 3, `strpos` 2, `instr` 2, `locate` 2, `repeat` 2, `reverse` 1, `concat` 1+, `concat_ws` 2+, `lpad` 2-3, `rpad` 2-3, `split_part` 3, `initcap` 1, `translate` 3, `ascii` 1, `unicode` 1, `chr` 1, `starts_with` 2, `ends_with` 2, `contains` 2, `overlay` 3-4, `position` 2, `bit_length` 1, `format` 1+ |
| Patterns | `regexp_like` 2-3, `regexp_ilike` 2, `regexp_replace` 3-4, `regexp_substr` 2-3, `regexp_match` 2-3, `regexp_count` 2-3, `regexp_instr` 2-3, `regexp_matches` 2-3, `regexp_split` 2-3 |
| Codes and hashes | `quote_literal` 1, `quote_ident` 1, `quote_nullable` 1, `md5` 1, `sha256` 1, `encode` 2, `decode` 2, `to_hex` 1, `to_oct` 1, `to_bin` 1 |
| JSON | `json_concat` 2, `json_build_array` 0+, `json_array` 0+, `json_build_object` 0+, `json_object` 0+, `to_json` 1, `json_extract` 1+, `json_value` 1-2, `json_exists` 1-2, `json_typeof` 1-2, `json_type` 1-2, `json_length` 1-2, `json_array_length` 1-2, `json_set` 3+, `json_insert` 3+, `json_replace` 3+, `json_remove` 2+, `json_append` 3+, `json_merge` 2, `json_merge_patch` 2, `json_patch` 2, `json_contains` 2, `json_within` 2, `json_keys` 1, `json_valid` 1, `json_has` 2 |

The operators `||`, `LIKE`, `ILIKE`, `->` and `->>` belong here as well.

## Date and time

| | Functions |
|---|---|
| Date and time | `now` 0, `current_timestamp` 0, `current_date` 0, `curdate` 0, `age` 1-2, `date_part` 2, `extract` 2, `date_trunc` 2, `to_char` 2, `to_date` 1-2, `to_timestamp` 1-2, `make_date` 3, `make_timestamp` 6, `last_day` 1, `datediff` 2, `date_add` 2, `date_sub` 2, `clock_timestamp` 0, `timezone` 2, `year` 1, `month` 1, `day` 1, `hour` 1, `minute` 1, `second` 1, `quarter` 1, `week` 1, `dayofweek` 1, `dayofyear` 1, `unix_timestamp` 1 |

`date_trunc('month', d)` and `extract(year FROM d)` work as in the standard. Times have no time zone; `timezone` changes one to another.

## Lookup

Looking something up is a join in SQL: [Joins](queries.md#joins). These help with missing values and types:

| | Functions |
|---|---|
| Missing values, types, state | `coalesce` 1+, `ifnull` 2, `nullif` 2, `greatest` 1+, `least` 1+, `grouping` 1-60, `current_database` 0, `current_user` 0, `session_user` 0, `uuid` 0, `gen_random_uuid` 0, `uuidv4` 0, `uuidv7` 0, `typeof` 1, `version` 0, `if` 3, `iif` 3, `num_nulls` 1+, `num_nonnulls` 1+, `as_type` 2 |
| Errors | `iserr` 1, `try` 1, `iferror` 2, `iserror` 1, `ifna` 2, `isna` 1 |

Functions such as `XLOOKUP` are among the [functions of formulas](formulas.md#lookup).

## Statistics

| | Aggregates |
|---|---|
| Counting and adding | `count`, `sum`, `avg`, `min`, `max`, `median`, `mode`, `any_value` |
| Spread | `stddev`, `stddev_samp`, `stddev_pop`, `variance`, `var_samp`, `var_pop`, `percentile_cont`, `percentile_disc` |
| Two columns | `corr`, `covar_pop`, `covar_samp`, `regr_slope`, `regr_intercept` |
| Truth and bits | `bool_and`, `every`, `bool_or`, `bit_and`, `bit_or`, `bit_xor` |
| Collecting | `string_agg`, `group_concat`, `array_agg`, `json_agg`, `json_object_agg`, `graph_agg`, `tree_agg`, `matrix_agg`, `vector_agg` |
| Windows only | `row_number`, `rank`, `dense_rank`, `percent_rank`, `cume_dist`, `ntile`, `lag`, `lead`, `first_value`, `last_value`, `nth_value` |

## Lists and LAMBDA

These give rows and stand behind `FROM`:

| | Table functions |
|---|---|
| Series and lists | `generate_series`, `unnest`, `string_to_table`, `regexp_split_to_table`, `regexp_matches_table` |
| JSON | `json_array_elements`, `json_array_elements_text`, `json_each`, `json_each_text`, `json_object_keys`, `json_table` |
| Structures | `graph_nodes`, `graph_edges`, `tree_nodes`, `machine_states`, `machine_transitions`, `matrix_elements`, `tensor_elements`, `struct_fields` |
| Files and versions | `archive_files`, `archive_find`, `archive_grep`, `version_history`, `version_branches`, `version_labels`, `version_tables`, `version_conflicts`, `set_rows`, `set_tables` |

`LAMBDA`, `MAP` and `REDUCE` are among the [functions of formulas](formulas.md#logic).

| | Functions |
|---|---|
| Graphs | `graph_nodes` 1, `graph_edges` 1, `graph_node_count` 1, `graph_edge_count` 1, `graph_degree` 2, `graph_in_degree` 2, `graph_out_degree` 2, `graph_neighbors` 2-3, `graph_is_directed` 1, `graph_is_dag` 1, `graph_shortest_path` 3-4, `graph_bfs` 2, `graph_dfs` 2, `graph_topo_sort` 1, `graph_connected_components` 1, `graph_strong_components` 1, `graph_pagerank` 1-2, `graph_betweenness` 1, `graph_subgraph` 2, `graph_to_adj_matrix` 1-2, `graph_from_edges` 1-3 |
| Trees | `tree_root` 1, `tree_parent` 2, `tree_children` 2, `tree_ancestors` 2, `tree_descendants` 2, `tree_leaves` 1-2, `tree_depth` 2, `tree_height` 1-2, `tree_size` 1-2, `tree_lca` 3, `tree_preorder` 1, `tree_postorder` 1, `tree_levelorder` 1, `tree_path` 2, `tree_subtree` 2, `tree_to_graph` 1, `tree_to_json` 1, `tree_from_nodes` 1 |
| State machines | `machine_states` 1, `machine_events` 1, `machine_initial` 1, `machine_accepting` 1, `machine_is_deterministic` 1, `machine_reachable_states` 1, `machine_dead_states` 1, `machine_step` 3, `machine_run` 2-3, `machine_trace` 2-3, `machine_accepts` 2-3, `machine_can_reach` 3 |
| Structs, enums, archives | `struct_get` 2-3, `struct_set` 3, `struct_values` 1, `struct_pick` 1+, `struct_omit` 1+, `enum_name` 2, `enum_value` 2, `enum_parse` 2, `archive_read` 2, `archive_text` 2 |

## Tensors

| | Functions |
|---|---|
| Vectors | `vec_distance` 2-4, `vec_wasserstein` 2, `vec` 0+, `vec_dot` 2, `vec_cross` 2, `vec_outer` 2, `vec_cosine` 2, `vec_norm` 1-2, `l2_distance` 2, `l1_distance` 2, `cosine_distance` 2, `inner_product` 2, `vector_norm` 1, `vector_dims` 1 |
| Matrices | `mat_exp` 1, `mat_log` 1, `mat_sqrt` 1, `mat_cos` 1, `mat_sin` 1, `mat_cosh` 1, `mat_sinh` 1, `mat_sign` 1, `mat_power` 2, `mat_schur` 1, `mat_hessenberg` 1, `mat_polar` 1, `mat_ldl` 1, `mat_eigvals` 1, `mat_svdvals` 1, `mat_slogdet` 1, `mat_logdet` 1, `mat_norm` 1-2, `mat_null_space` 1, `mat_orth` 1, `mat_lstsq` 2, `mat_solve_triangular` 2-4, `mat_cholesky_solve` 2, `mat_sylvester` 3, `mat_lyapunov` 2, `mat_dlyapunov` 2, `mat_care` 4, `mat_dare` 4, `mat_geig` 2, `mat_procrustes` 2, `mat_kron` 2, `mat_khatri_rao` 2, `mat_block_diag` 1+, `mat_chain` 1+, `mat_toeplitz` 1-2, `mat_hankel` 1-2, `mat_circulant` 1, `mat_vander` 1-3, `mat_companion` 1, `mat_hilbert` 1, `mat_pascal` 1, `mat_hadamard` 1, `mat_cdist` 1-4, `mat_cov` 1-3, `mat_corr` 1-2, `mat_pca` 1-2, `mat_assign` 1-2, `matrix_from_elements` 1, `mat` 2+, `mat_mul` 2, `mat_trace` 1, `mat_rank` 1, `mat_det` 1, `mat_inv` 1, `mat_pinv` 1, `mat_solve` 2, `mat_eig` 1, `mat_svd` 1, `mat_qr` 1, `mat_cholesky` 1, `mat_lu` 1, `mat_diag` 1, `mat_cond` 1 |
| Tensors | `tensor_isclose` 2-4, `tensor_where` 3, `tensor_lerp` 3, `tensor_std` 1-4, `tensor_var` 1-4, `tensor_median` 1-3, `tensor_quantile` 1-4, `tensor_logsumexp` 1-3, `tensor_norm` 1-4, `tensor_any` 1-3, `tensor_all` 1-3, `tensor_count_nonzero` 1-3, `tensor_ptp` 1-3, `tensor_skew` 1-3, `tensor_kurtosis` 1-3, `tensor_nansum` 1-3, `tensor_nanmean` 1-3, `tensor_nanmin` 1-3, `tensor_nanmax` 1-3, `tensor_nanstd` 1-4, `tensor_nanmedian` 1-3, `tensor_cumprod` 1-2, `tensor_cummax` 1-2, `tensor_cummin` 1-2, `tensor_logcumsumexp` 1-2, `tensor_log_softmax` 1-2, `tensor_softmin` 1-2, `tensor_normalize` 1-3, `tensor_zscore` 1-3, `tensor_minmax` 1-4, `tensor_flip` 1-2, `tensor_diff` 1-3, `tensor_sort` 1-3, `tensor_argsort` 1-3, `tensor_topk` 2-4, `tensor_unique` 1, `tensor_searchsorted` 2-3, `tensor_bincount` 1-3, `tensor_histogram` 1-4, `tensor_nonzero` 1, `tensor_isin` 2, `tensor_select` 2, `tensor_average` 2-3, `tensor_stack` 1+, `tensor_tile` 2-9, `tensor_repeat` 2-3, `tensor_roll` 2-3, `tensor_pad` 2-4, `tensor_squeeze` 1-2, `tensor_expand` 1-2, `tensor_broadcast` 2-9, `tensor_take` 2-3, `tensor_gather` 2-3, `tensor_segment` 2-4, `tensor_one_hot` 1-2, `tensor_tril` 1-2, `tensor_triu` 1-2, `tensor_frame` 2-3, `tensor_split` 2-3, `tensor_linspace` 2-3, `tensor_logspace` 2-4, `tensor_full` 2-9, `tensor_random` 2-9, `tensor_random_normal` 2-9, `tensor_permutation` 2, `tensor_meshgrid` 1-7, `tensor_einsum` 2-9, `tensor_dot` 2-3, `tensor_matmul` 2, `tensor_zeros` 1-8, `tensor_ones` 1-8, `tensor_eye` 1, `tensor_range` 2-3, `tensor_shape` 1, `tensor_ndim` 1, `tensor_size` 1, `tensor_reshape` 2-9, `tensor_transpose` 1-2, `tensor_flatten` 1, `tensor_slice` 3-4, `tensor_concat` 1+, `tensor_get` 2-9, `tensor_add` 2, `tensor_sub` 2, `tensor_mul` 2, `tensor_div` 2, `tensor_pow` 2, `tensor_least` 2, `tensor_most` 2, `tensor_sum` 1-2, `tensor_mean` 1-2, `tensor_max` 1-2, `tensor_min` 1-2, `tensor_prod` 1-2, `tensor_argmax` 1-2, `tensor_argmin` 1-2, `tensor_softmax` 1-2, `tensor_cumsum` 1-2 |
| Signals | `rfft` 1, `irfft` 1-2, `fft2` 1, `ifft2` 1, `fftshift` 1-2, `ifftshift` 1-2, `fftfreq` 1-2, `rfftfreq` 1-2, `dct` 1-3, `idct` 1-3, `signal_hilbert` 1, `signal_envelope` 1, `signal_window` 2-4, `signal_filter` 3-4, `signal_filtfilt` 3-4, `signal_butter` 2-4, `signal_firwin` 2-5, `signal_freqz` 2-3, `signal_savgol` 3-4, `signal_medfilt` 1-3, `signal_detrend` 1-3, `signal_unwrap` 1-2, `signal_resample` 2-3, `signal_periodogram` 1-2, `signal_welch` 1-4, `signal_find_peaks` 1-4, `signal_correlate` 2-3, `signal_convolve` 2-3, `fft` 1, `ifft` 1, `convolve` 2, `spectrum` 1 |
| Layers of networks | `nn_confusion` 2-3, `nn_conv1d` 2-6, `nn_conv2d` 2-6, `nn_conv_transpose1d` 2-5, `nn_conv_transpose2d` 2-5, `nn_max_pool1d` 1-4, `nn_max_pool2d` 1-4, `nn_avg_pool1d` 1-4, `nn_avg_pool2d` 1-4, `nn_layer_norm` 1-3, `nn_rms_norm` 1-3, `nn_batch_norm` 1-2, `nn_group_norm` 2-3, `nn_attention` 3-5, `nn_glu` 1-2, `nn_positions` 2-3 |
| Losses | `loss_mse` 2-3, `loss_mae` 2-3, `loss_huber` 2-4, `loss_smooth_l1` 2-4, `loss_bce` 2-3, `loss_bce_logits` 2-3, `loss_kl` 2-3, `loss_hinge` 2-4, `loss_soft_margin` 2-3, `loss_poisson` 2-3, `loss_gaussian` 3-4, `loss_cross_entropy` 2-4, `loss_nll` 2-3, `loss_triplet` 3-5, `loss_cosine` 3-5 |

## Media

| | Functions |
|---|---|
| Any file | `model_run` 1+, `model_info` 1, `vcol_info` 1, `media_info` 1, `media_format` 1, `media_convert` 2-3, `media_tensor` 1-2, `media_exif` 1, `media_gps` 1, `media_thumbnail` 1, `media_tags` 1, `media_set_tags` 2, `media_strip` 1, `media_set_exif` 2, `media_cover` 1, `media_streams` 1, `media_packets` 1-3, `media_keyframes` 1-2 |
| Pictures | `image_detect` 2-3, `image_resize` 3-4, `image_scale` 2-3, `image_crop` 5, `image_pad` 5-7, `image_rotate` 2-4, `image_flip` 2, `image_warp` 2-4, `image_grayscale` 1, `image_hash` 1, `image_hash_distance` 2, `image_psnr` 2, `image_ssim` 2, `image_mse` 2, `rasterize` 3-4, `raster_tile` 3, `raster_mosaic` 2, `raster_text` 1-4, `image_width` 1, `image_height` 1, `image_channels` 1, `image_orient` 1-2, `image_threshold_level` 1-2, `image_label` 1-2, `image_regions` 1-3, `image_contours` 1-3, `image_distance` 1, `image_skeleton` 1, `image_fill_holes` 1-2, `image_remove_small` 1-2, `image_watershed` 1-2, `image_slic` 2-4, `image_flood_fill` 4-5, `image_moments` 1, `image_inpaint` 2-3, `image_corners` 1-4, `image_features` 1-2, `image_match` 2-4, `image_homography` 1-2, `image_lines` 1-3, `image_circles` 3-4, `image_find` 2-4, `image_align` 2, `image_hog` 1-3, `image_lbp` 1, `image_glcm` 1-4, `image_integral` 1, `image_radon` 1-2, `image_polar` 1-5, `image_swirl` 2-3, `image_remap` 3, `image_blend` 2-4, `image_overlay` 2-5, `image_draw_line` 5-7, `image_draw_rectangle` 5-7, `image_draw_ellipse` 5-7, `image_draw_polygon` 2-4, `image_draw_text` 4-6, `image_stats` 1, `image_entropy` 1, `image_sharpness` 1, `image_colorfulness` 1, `image_noise` 1, `boxes_iou` 2, `boxes_nms` 2-3 |
| Filters and outlines | `filter_box_blur` 2, `filter_gaussian_blur` 2-3, `filter_median` 2, `filter_bilateral` 4, `filter_motion_blur` 3, `filter_radial_blur` 4, `filter_sharpen` 1-2, `filter_unsharp_mask` 3-4, `filter_sobel` 1-2, `filter_laplacian` 1-2, `filter_canny` 3, `filter_convolve` 2, `filter_erode` 2, `filter_dilate` 2, `filter_open` 2, `filter_close` 2, `filter_fft` 2, `filter_adaptive_threshold` 1-4, `filter_niblack` 1-3, `filter_sauvola` 1-3, `filter_hysteresis` 3, `filter_scharr` 1, `filter_prewitt` 1, `filter_roberts` 1, `filter_gabor` 2-5, `filter_dog` 2-3, `filter_log` 2, `filter_rank` 2-3, `filter_gradient` 1-2, `filter_tophat` 1-2, `filter_blackhat` 1-2, `filter_emboss` 1, `filter_diffuse` 1-3, `filter_tv` 1-3, `filter_wiener` 1-3, `filter_entropy` 1-2, `contour_area` 1, `contour_length` 1-2, `contour_simplify` 2, `contour_hull` 1, `contour_box` 1, `contour_circle` 1 |
| Colours | `color_convert` 2-3, `color_split` 1, `color_merge` 1-4, `color_brightness` 2, `color_contrast` 2, `color_gamma` 2, `color_hue` 2, `color_saturation` 2, `color_invert` 1, `color_threshold` 2-4, `color_histogram` 1-2, `color_hist_eq` 1-2, `color_apply_lut` 2, `color_threshold_auto` 1-2, `color_posterize` 2, `color_solarize` 1-2, `color_sepia` 1, `color_autocontrast` 1-3, `color_sigmoid` 1-3, `color_log` 1-2, `color_white_balance` 1, `color_match` 2, `color_map` 1-2, `color_in_range` 3, `color_quantize` 2-3, `color_palette` 2 |
| Film | `video_crossfade` 2-3, `video_fade` 1-4, `video_overlay` 2-7, `video_title` 2-6, `video_subtitles` 2-4, `video_loop` 2, `video_freeze` 3, `video_pick` 2, `video_stack` 2-3, `video_contact_sheet` 1-4, `video_background` 1-2, `video_motion` 1, `video_timestamps` 1, `video_difference` 1-2, `video_track` 5-6, `video_audio` 1, `video_with_audio` 2-3, `video_frame` 2, `video_frame_at` 2, `video_trim` 3, `video_reverse` 1, `video_speed` 2-3, `video_set_fps` 2-3, `video_keyframes` 1-2, `video_scene_cuts` 1-2, `video_to_frames` 1-4, `video_from_frames` 2, `video_concat` 1+, `video_stabilize` 1-2, `video_optical_flow` 1-3, `video_fps` 1, `video_duration` 1, `video_frame_count` 1 |
| Sound | `audio_sample_rate` 1, `audio_channels` 1, `audio_duration` 1, `audio` 2, `audio_lowpass` 2-3, `audio_highpass` 2-3, `audio_bandpass` 3-4, `audio_notch` 2-3, `audio_eq` 2, `audio_samples` 1-3, `audio_gain` 2, `audio_normalize` 1-2, `audio_loudness` 1, `audio_resample` 2, `audio_time_stretch` 2, `audio_pitch_shift` 2, `audio_denoise` 1-2, `audio_trim` 2-3, `audio_concat` 1+, `audio_mono` 1, `audio_peaks` 1-2, `audio_stft` 1-4, `audio_istft` 2-4, `audio_spectrogram` 1-4, `audio_mel_spectrogram` 1-4, `audio_mfcc` 1-4, `audio_rms` 1-3, `audio_zero_crossings` 1-3, `audio_centroid` 1-3, `audio_bandwidth` 1-3, `audio_rolloff` 1-4, `audio_flatness` 1-3, `audio_contrast` 1-3, `audio_chroma` 1-3, `audio_tonnetz` 1-3, `audio_onset_strength` 1-2, `audio_onsets` 1-3, `audio_tempo` 1-2, `audio_beats` 1-3, `audio_pitch` 1-5, `audio_cqt` 1-5, `audio_harmonic` 1-2, `audio_percussive` 1-2, `audio_griffin_lim` 2-4, `audio_delta` 1-2, `audio_to_db` 1-3, `audio_from_db` 1-2, `audio_mel_filters` 1-3, `audio_dtw` 2, `audio_snr` 2, `audio_si_sdr` 2, `audio_crest` 1, `audio_peak_db` 1, `audio_find_silence` 1-3, `audio_split` 1-3, `audio_preemphasis` 1-2, `audio_deemphasis` 1-2, `audio_mulaw_encode` 1-2, `audio_mulaw_decode` 1-2, `audio_fade` 1-4, `audio_reverse` 1, `audio_repeat` 2, `audio_pan` 2, `audio_channel` 2, `audio_strip` 1-2, `audio_compress` 1-6, `audio_limit` 1-3, `audio_gate` 1-4, `audio_echo` 1-3, `audio_reverb` 1-4, `audio_chorus` 1-4, `audio_flanger` 1-4, `audio_phaser` 1-3, `audio_tremolo` 1-3, `audio_vibrato` 1-3, `audio_overdrive` 1-2, `audio_bass` 2-3, `audio_treble` 2-3, `audio_remove_dc` 1, `audio_crossfade` 2-3, `audio_overlay` 2-4, `audio_merge_channels` 1+, `audio_silence` 1-3, `audio_tone` 2-5, `audio_chirp` 3-6, `audio_noise` 1-5, `hz_to_midi` 1, `midi_to_hz` 1, `hz_to_note` 1, `note_to_hz` 1, `hz_to_mel` 1, `mel_to_hz` 1 |

Which formats can be decoded is listed under [known limits](../../notes/known-limits.md). A format that Vcol does not decode needs an [add-on](../../guides/add-ons.md).

---

[Back to the overview](README.md)
