#pragma once
#ifndef YTEC_VSS_ESP_SOURCE_DIAGNOSTIC
#error Diagnostic target only
#endif
#include <Windows.h>
namespace esp_native_io::detail {
enum class Completion {waiting,terminal,park};
inline Completion classify_completion(DWORD wait,BOOL ok,DWORD error)noexcept{
 if(wait==WAIT_TIMEOUT)return Completion::waiting;
 if(wait!=WAIT_OBJECT_0)return Completion::park;
 if(ok||error==ERROR_OPERATION_ABORTED||error==ERROR_HANDLE_EOF||error==ERROR_BROKEN_PIPE)
  return Completion::terminal;
 return Completion::park;
}
}
