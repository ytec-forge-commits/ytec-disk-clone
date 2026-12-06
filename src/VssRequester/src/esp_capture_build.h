#pragma once

#if !defined(YTEC_VSS_ESP_CLONE_SOURCE) && !defined(YTEC_VSS_ESP_SOURCE_DIAGNOSTIC)
#error The native ESP reader is private to system clone capture and its isolated diagnostics
#endif

#if defined(YTEC_VSS_ESP_CLONE_SOURCE) || defined(YTEC_VSS_ESP_NTFS_DIAGNOSTIC)
#define YTEC_VSS_ESP_VERIFY_NTFS
#endif

#if defined(YTEC_VSS_ESP_CLONE_SOURCE) || defined(YTEC_VSS_ESP_ALLOW_LOCKED_LOG_DIAGNOSTIC)
#define YTEC_VSS_ESP_ALLOW_KNOWN_LOCKED_LOG
#endif
