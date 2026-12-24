Updated source files for review items 1–5 (based on SW-1.0.369).

1. notifier.c — preserve outstanding BTstack ATT request across slot reset; stamp request with handle/generation and reject stale callback opportunities.
2. spsc_queue.c/.h — reserve two free buffers from DATA traffic for OPEN/CLOSE and reduce lifecycle wait to 10 ms.
3. msglog.c/.h — document and retain startup-only lazy initialization; explicit MsgLog_Init remains the initialization entry point. Call MsgLog_Init for each log before launching core 1.
4. atom.c — check FLOAT_TYPE after narrowing conversion to catch float overflow.
5. conn.c/.h — widen connection generation to uint32_t; notifier and SPSC generation storage/signatures updated too.

Integration notes:
- Update any other Conn_Gen()/packet_processor_t declarations or local variables in the project to uint32_t (search all references).
- The SPSC reserve assumes core 0 remains the sole producer and core 1 the sole consumer. OPEN/CLOSE can still fail if both reserved buffers are occupied and the 10 ms wait expires; callers must retain their existing failure handling.
- BTstack request callback behavior should be confirmed against the exact BTstack version. This code avoids reusing an old callback as a send grant for a new generation, but has not been compiled or hardware-tested.
