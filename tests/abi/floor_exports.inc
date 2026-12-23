ABI_FUNCTION(ffssw_checkpoint, ffssw_status, const ffssw_index *, const uint16_t *, size_t)
ABI_FUNCTION(ffssw_get_abi_version, ffssw_status, uint32_t *)
ABI_FUNCTION(ffssw_get_generation, ffssw_status, const ffssw_index *, ffssw_generation *)
ABI_FUNCTION(ffssw_index_release, void, ffssw_index *)
ABI_FUNCTION(ffssw_open_folder, ffssw_status, const uint16_t *, size_t, ffssw_scan_cancel, void *, ffssw_index **, uint64_t *)
#if FFSSW_ABI_VERSION >= 2
ABI_FUNCTION(ffssw_open_volume, ffssw_status, ffssw_root, ffssw_scan_cancel, void *, ffssw_index **, uint64_t *, ffssw_volume_cursor *)
#else
ABI_FUNCTION(ffssw_open_volume, ffssw_status, uint16_t, ffssw_scan_cancel, void *, ffssw_index **, uint64_t *, ffssw_volume_cursor *)
#endif
ABI_FUNCTION(ffssw_path_copy, ffssw_status, const ffssw_query *, ffssw_entry_id, uint16_t *, size_t, size_t *)
ABI_FUNCTION(ffssw_query_cancel, void, ffssw_query *)
ABI_FUNCTION(ffssw_query_create, ffssw_status, const ffssw_index *, const uint16_t *, size_t, uint32_t, ffssw_query **)
ABI_FUNCTION(ffssw_query_next, ffssw_status, ffssw_query *, ffssw_entry_id *, size_t, size_t *)
ABI_FUNCTION(ffssw_query_release, void, ffssw_query *)
ABI_FUNCTION(ffssw_rebuild, ffssw_status, ffssw_index *, ffssw_scan_cancel, void *)
ABI_FUNCTION(ffssw_refresh, ffssw_status, ffssw_index *, ffssw_scan_cancel, void *)
#if FFSSW_ABI_VERSION >= 2
ABI_FUNCTION(ffssw_restore_volume, ffssw_status, ffssw_root, const uint16_t *, size_t, ffssw_scan_cancel, void *, ffssw_index **, uint32_t *)
#else
ABI_FUNCTION(ffssw_restore_volume, ffssw_status, uint16_t, const uint16_t *, size_t, ffssw_scan_cancel, void *, ffssw_index **, uint32_t *)
#endif
ABI_FUNCTION(ffssw_shutdown, ffssw_status, ffssw_index *)
