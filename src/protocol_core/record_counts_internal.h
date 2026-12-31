#pragma once

#include "complete_record_codec.h"

// 计数只在插桩目标存在；生产宏不携带计数存储，也不是性能承诺。
#if defined(PAE_ENABLE_OPERATION_COUNTERS)
#define PAE_OPERATION_COUNTS_PARAMETER , CodecOperationCounts& counts
#define PAE_OPERATION_COUNTS_ARGUMENT , counts
#define PAE_INCREMENT_OPERATION_COUNT(member) (++counts.member)
#else
#define PAE_OPERATION_COUNTS_PARAMETER
#define PAE_OPERATION_COUNTS_ARGUMENT
#define PAE_INCREMENT_OPERATION_COUNT(member) ((void)0)
#endif
