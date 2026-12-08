## v7.3.9
December 08 2026

#### Fixed
- `await()` and `then()` on a callback `futres` return the transaction outcome when the call has already finished. They no longer block forever in that case. Fixed the following issues reported by [@k-wasniowski](https://github.com/k-wasniowski): [#141](https://github.com/pubnub/c-core/issues/141).

## v7.3.8
November 23 2026

#### Fixed
- `pubnub_url_encode` returns -1 instead of writing past the destination buffer. `pbcc_decrypt_message` returns a null or empty message unchanged and sets `out_len` to 0, and `pbjson_find_end_element` and `pbjson_get_object_value` stop at the end of the caller's buffer.

#### Modified
- Push and manual runs analyze the OpenSSL and POSIX socket builds with clang-tidy. A finding fails the job when it is new or more frequent than its entry in `.github/clang-tidy-baseline.txt`.

## v7.3.7
October 26 2026

#### Fixed
- `pubnub_generate_uuid_v1_time` copied from the address of the `i_node` parameter instead of the six node bytes the caller passed. The node field of a version 1 UUID now matches that input.
- `pbmd5_digest` and `pbmd5_digest_str` passed `M_ctx` to `MD5_Final` while the bytes were hashed in `M_ctx_`. Those macros now finalize the context they initialized and updated, in both `lib/md5/pbmd5.h` and `openssl/pbmd5.h`.
- When `PUBNUB_USE_EXTERN_C` is set, `pubnub_version.h` and the POSIX and Windows C++ version sources declare and define `pubnub_uname`, `pubnub_uagent`, and the other version functions with C linkage. C++ callers, including core sources built as C++, resolve the same symbols as C. Fixed the following issues reported by [@MarcGeh](https://github.com/MarcGeh), [@spectrbro](https://github.com/spectrbro) and [@polar91760](https://github.com/polar91760): [#106](https://github.com/pubnub/c-core/issues/106), [#242](https://github.com/pubnub/c-core/issues/242) and [#225](https://github.com/pubnub/c-core/issues/225).

## v7.3.6
October 08 2026

#### Modified
- Document category permissions usage in `pubnub_grant_token` function.

## v7.3.5
September 24 2026

#### Fixed
- Replace the compile-time `PUBNUB_MAX_DNS_SERVERS_MASK` exhaustion check with a `last_server_reached` flag set by `get_dns_ip`, and make `rotations_count` an unsigned field reset per transaction, so IPv4 resolution gives up instead of looping forever.
- Guard the `AF_INET6` spare-address branch in `try_TCP_connect_spare_address` with `#if PUBNUB_USE_IPV6` so `PUBNUB_USE_IPV6=0` builds compile.

#### Modified
- Add a `run-tests.yml` job that compiles the socket transport with `PUBNUB_USE_IPV6=0` to keep the IPv4-only build from breaking again.
- Add `pubnub_dns_rotation_unit_test` over the real `get_dns_ip` and `pbpal_dns_rotate_server` to assert bounded termination and primary re-selection after a rotation.

## v7.3.4
September 10 2026

#### Fixed
- `pbpal_check_tls` in OpenSSL and mbedTLS backends stored `pbpal_handle_socket_condition` result in `int` and passed it to `pubnub_res_2_string(enum pubnub_res)` which is a hard error in C++.

## v7.3.3
September 08 2026

#### Fixed
- Qualify `method` in `pubnub_publish_ex()` and `method_verb` in `pn_gen_pam_v3_sign()` as `const char*` so C-core compiles when `.c` files are built as C++.

## v7.3.2
August 31 2026

#### Fixed
- `PUBNUB_LOG_TRACE` in `pubnub_free_with_timeout` dereferenced `pbp` after `pubnub_free` had already released the context and its logger manager. Replaced with a pre-loop trace that logs while the context is still valid.
- `PUBNUB_LOG_TRACE` in the success branch of `pubnub_heartbeat_free_thumpers` dereferenced `heartbeat_pb` after `pubnub_free_with_timeout` had released the context. Moved the trace log before the free call.
- The `PBS_NULL` early-return path in `pubnub_free` called `free(pb)` on a pointer into the static `m_aCtx` array which is undefined behavior. Removed the call since the static context is already reusable in `PBS_NULL` state.

#### Modified
- `pbcc_deinit` frees the logger manager so platform-specific trace logs in `pbpal_free` (such as the OpenSSL unexpected-socket warnings) were dead code. Swapping the call order lets those diagnostics emit while the logger is still alive.

## v7.3.1
August 05 2026

#### Fixed
- `pbcc_fetch_history_prep` was the only prep function not appending the `uuid` query parameter that identifies the client. Retrieve `user_id` from the context and pass it as the `uuid` param so the request matches the contract used by every other API call.

#### Modified
- Add six tests covering default options, all options enabled, custom user ID, auth key, in-progress guard, and 403 error handling. Each test verifies the full outgoing URL including the `uuid` parameter.

## v7.3.0
July 30 2026

#### Added
- `fill_sspi_identity` now splits `DOMAIN\user` and `user@domain` formats into separate User and Domain fields so proxies requiring domain-qualified credentials can authenticate.

#### Fixed
- Reset `http_buf_len` to 0 in `pbproxyFinRetry` so the stale 407 body length does not trip the assert guarding `proxy_saved_path` memcpy on the next CONNECT attempt.
- The warning fired on the normal case instead of when SSPI needs more space than our buffer provides. Flip the comparison and update the log message.

#### Modified
- Replace the 512-byte stack buffer with `pbbase64_decode_alloc_std` so large NTLM Type-2 challenges from domain-joined proxies are no longer silently dropped.
- NTLMv2 Type-3 with extended target info and MIC frequently exceeds 1024 bytes. Raised to 4096 to cover all known SSPI scenarios.
- Add tests for oversized 407 body triggering retry-path assert, and direct `pbntlm_core_handle` tests with 600, 2048, and 4200 byte challenges.

## v7.2.5
July 30 2026

#### Fixed
- Clear the IPv6 address buffer in `get_dns_ip()` when a server is skipped due to prior failure marking, so `user_provided_ipv6_dns` correctly becomes false and the rotation falls through to IPv4 DNS servers.

## v7.2.4
June 22 2026

#### Fixed
- Fix timer-list assert in callback API on Windows when closing or reconnecting during async DnsQueryEx DNS resolution.

#### Modified
- Harden callback API timer-list handling on all platforms: remove before re-add in `pbntf_got_socket_callback()`, and always unregister watcher/timer/queue state from `pbpal_close()/pbpal_free()` on callback builds.

## v7.2.3
May 21 2026

#### Fixed
- When building a subscription’s subscribable set, caller-supplied options now actually override `receive_presence_events` instead of copying `sub->options` again, so set-level presence settings are applied consistently.
- Removal no longer decrements the listener refcount twice (once manually and once in the array destructor), and add paths release the allocator's transient ref at the end, so shared listeners are not freed too early (use-after-free for N≥3 arrays) and global listeners are not leaked after a single remove.

## v7.2.2
May 14 2026

#### Fixed
- Replace inline `select()`/`FD_SET` with `poll()` on non-Windows platforms in `pbpal_check_connect()`. On Linux and macOS `FD_SET` writes to a fixed 1024-bit bitmap and corrupts the stack when a socket fd value exceeds `FD_SETSIZE`. `poll()` has no fd-value limitation. Windows retains `select()` because its `fd_set` is array-based and safe.

#### Modified
- Add `pbpal_ntf_callback_poller_poll_unit_test.c` covering init/deinit, save/remove, watch events, poll detection of readable and writable sockets, multiple sockets, socket update, and a high fd number test case (fd=1500) that validates the fix for the `FD_SETSIZE` overflow.

## v7.2.1
May 06 2026

#### Fixed
- Initialise logger request/response buffers in pbcc_init to make sure that the loggers doesn't receive junked data when cancelation occurs before request preparation.
- Fixed data race in situation when one logger used via logger_manager is being called from two different contexts.

## v7.2.0
April 22 2026

#### Added
- Allow users to select if they want to cache or consume the value of the cypher key depending on their crypto module implementation.

## v7.1.3
April 16 2026

#### Modified
- Add Windows async DNS resolution via `DnsQueryEx` and improve IPv6 fallback.

## v7.1.2
March 18 2026

#### Fixed
- Fix ABI mismatch where posix/windows sources picked the local `pubnub_internal.h` (wrong struct pubnub_pal size) on OpenSSL builds, so timeout fields were read as 0 and triggered an assertion. Use #include <pubnub_internal.h> so the include path selects the correct header per build.
- Add missing `pubnub_uagent()` function implementation for OpenSSL platform as declared in `pubnub_version.h`. Update `pubnub_uname()` format to match Windows and POSIX implementations and add `PUBNUB_SDK_VERSION_SUFFIX` support.

## v7.1.1
March 12 2026

#### Fixed
- Move `offset_buf` declaration outside the `if` block so it remains in scope when `ENCODE_URL_PARAMETERS` reads the stored pointer.
- Initialize `part_sign` to `NULL` instead of `(char*)""` to avoid undefined behavior when `free()` is called in non-crypto builds.
- Each DNS query now gets a random 16-bit transaction ID via `rand()`, seeded once with `time(NULL)`. IDs are stored in `dns_queries_tracking` and validated on response to ensure concurrent A and AAAA queries have distinct IDs per RFC 5452. Fixed the following issues reported by [@katzoded](https://github.com/katzoded): [#243](https://github.com/pubnub/c-core/issues/243).
- Filter DNS server addresses with first `octet >= 224` in `is_valid_ipv4`. Multicast, reserved/Class E, and broadcast ranges are not valid DNS server addresses.
- Release `ee->mutw` before calling PubNub APIs or `pbcc_ee_handle_event` to prevent lock-order inversion with the IO callback thread in both subscribe and unsubscribe paths. Add deadlock regression test covering all unsubscribe paths.
- Move `m_lock` acquisition after `pbcc_deinit()`/`pbpal_free()` because they don't need the global allocator lock and `pbcc_subscribe_ee_free` re-locks the non-recursive `m_lock` via `pubnub_register_callback` → `pb_valid_ctx_ptr`, causing self-deadlock on the same thread.
- Entity can outlive its parent `pubnub_t` context, so logging through `_entity->pb` is a use-after-free.
- Replace header-only probe (`QDCOUNT=0`) with a proper A-query for `example.com` and validate response transaction ID, fixing false negatives on resolvers that silently drop malformed packets.

#### Modified
- Move `pubnub_internal.h` include above `windows.h` in `pbcc_logger_manager.c` so `winsock2.h` is included first, preventing redefinition errors in builds without `_WINSOCKAPI_` defined.
- Use `%u` instead of `%d` for `unsigned int` `count` in `snprintf` to match the actual type.
- Add buffer edge cases, result stability, broadcast/multicast filtering, no-DNS adapter handling, adapter flapping stress test, and multiple DNS per adapter phases. Extend baseline with multicast check and IPv6 with duplicate detection.

## v7.1.0
March 03 2026

#### Added
- Add new logger API methods to C++ `pubnub::context`, Qt `pubnub_qt`, and Qt `pubnub::context` classes, guarded by `PUBNUB_USE_LOGGER`.

#### Modified
- Change `PUBNUB_LOG_MAP_SET_BOOL` to `PUBNUB_LOG_MAP_SET_NUMBER` for `opt.limit` and `opt.offset` (both `unsigned`) in `pubnub_here_now_ex` and `pubnub_global_here_now_ex` so the actual numeric values are logged instead of being truncated to `true`/`false`.
- Use `pbms_start`/`pbms_elapsed` and `pb_sleep_ms` in `pubnub_free_with_timeout` to avoid a CPU-spinning loop and to fix portability issues with `clock()` on some platforms.
- Add `PUBNUB_LOG_DEBUG` messages for hostname resolution, selected DNS server, resolved addresses, and address family across POSIX/Windows sockets, FreeRTOS, and Microchip Harmony platforms, and promote existing connect-address logs from `TRACE` to `DEBUG`.
- Adjust log levels for missing DNS record messages to better match the severity of each event.

## v7.0.2
February 27 2026

#### Modified
- Relocate debug log from `pubnub_enforce_api` setter to `pubnub_init` config output under runtime selection guards.

## v7.0.1
February 26 2026

#### Fixed
- Add `pubnub_internal.h` and `pubnub_logger_internal.h` includes to `pbcc_subscribe_event_engine_events.c` and `pbcc_crypto.c` for logger macro availability.
- Move `set->ee` assignment before `pubnub_subscription_set_add` calls to prevent crash on uninitialized `set->ee->pb` dereference.

## v7.0.0
February 26 2026

#### Added
- BREAKING CHANGES: Added support for extendable logging, which can log structured data and allow to register customer loggers.
- Added default logger for POSIX/Windows (`stdio`), and separate for FreeRTOS and Harmony.
- Now request / response is logged as single log entries.
- Added mechanism to drastically reduce the amount of logs generated with `sync` await interface.
- Added way to set pn_sdk in runtime.

#### Fixed
- Fix issue because of which `pubnub_unsubscribe_with_subscription` and `pubnub_unsubscribe_with_subscription_set` nullified passed pointer even if "user" code still owns it.
- Save mutex to local variable before freeing subscription and subscription_set to avoid dereferencing freed memory on unlock/destroy.
- Unregister PubNub callback in `pbcc_subscribe_ee_free()` so late async completions do not invoke it with freed `ee` as user_data.
- `pbarray_remove()` uses pointer equality; match by (callback, user_data) and remove by index with `pbarray_remove_element_at()` so the intended listener is actually removed.
- Move NULL check for `cryptor_header` before the first dereference in `pbcc_cryptor_header_v1_to_alloc_block` and remove the redundant check.
- Guard `subs` dereference in `pubnub_subscription_set_union` and `pubnub_subscription_set_subtract` with a NULL check before the loop.
- Fix adding long message actions by disabling Gzip compression.
- Access `.ipv4` member when assigning parsed address to `dns_bytes`.
- Use `getsockname()` to verify a Global Unicast source (2000::/3) instead of trusting `connect()`.

#### Modified
- Fixed issues because of which TLS read returned right away to the state machine without even waiting for `select`.

## v6.2.0
December 10 2025

#### Added
- Add working IPv6 route detection to decide the preferable connection interface.
- When built with `PUBNUB_DNS_SERVERS_VALIDATION_TIMEOUT` set to delay in milliseconds, system DNS servers' discovery will make an actual DNS query, and the value will be used as a request timeout.
- Add handling of the IPv6 proxy address provided by automated (or PAC) proxy discovery API.

#### Fixed
- Fix issue because of which `pubnub_await` wasn't waiting after `pubnub_cancel` has been called.
- Fix `WinHttpGetProxyForUrl` usage with URL with schema instead of domain only.
- Fix issue with `/etc/resolv.conf` parsing where untrimmed string produced wrong address.
- Some Windows-related interfaces, because of different `pubnub_` struct layouts caused by different  `pubnub_config.h` type aliases and pre-processing macros, accessed and modified wrong fields.
- Fix `set_from_url4proxy` for proper `lpszProxy` parsing.

#### Modified
- Add defaults for `PUBNUB_ADVANCED_KEEP_ALIVE` in all related `pubnub_config.h` files.
- When built with IPv6 support, first try to use any of the user-provided IPv6 DNS servers before falling back to the user-provided IPv4 before falling back to the address provided by a well-known DNS provider.
- When built with IPv6 support, SDK will send two queries to receive both records and decide which will be most suitable for currently available routing.

## v6.1.0
November 17 2025

#### Added
- Added SNI (Server Name Indication) support for TLS connections.
- Added hostname verification for SSL/TLS certificates to prevent MITM attacks.

#### Modified
- Update bundled certificates (added Amazon Root CA 1) which is used for secured connection and peers verification.
- Filter out DNS servers received from disconnected adapters, loopback, and APIPA addresses.
- Added tests to test DNS server discovery in a controlled Windows environment (manual).

## v6.0.0
November 07 2025

#### Added
- BREAKING CHANGES: Add `limit` and `offset` parameters to `pubnub_here_now_options` used in `pubnub_here_now_ex`. Set `limit` to be set to default (`1000`) for `pubnub_here_now` (not ex) function.

#### Modified
- Try receiving DNS servers with `DnsQueryConfig` and fallback to the adapters with `GetAdaptersAddresses`.

## v5.4.0
October 21 2025

#### Added
- Provide interfaces (`pubnub_use_tcp_keep_alive`, `pubnub_dont_use_tcp_keep_alive`, `use_tcp_keep_alive`, and `dont_use_tcp_keep_alive`) to set up active TCP connection keep-alive packet sending.

#### Fixed
- Replace the Windows API, which in a multithreaded environment became a reason for crashes during the DNS resolution process.
- Fix the issue because of which client created a secondary connection when built with `PUBNUB_USE_IPV6` support.

## v5.3.2
September 23 2025

#### Fixed
- Fix the issue because of which `poll` always returned immediately without waiting for the actual event (TLS handshake flow uses proper watcher now).

## v5.3.1
September 17 2025

#### Fixed
- Add fix to CPP wrapper to fix guard crash that could happen during freeing context.

## v5.3.0
September 02 2025

#### Added
- Add a field that lets the user specify a timetoken for catch-up or `0` to make an initial / handshake subscription.

#### Fixed
- Fix subscribe v2 types visibility when `USE_SUBSCRIBE_V2` not set.

## v5.2.0
August 19 2025

#### Added
- Expose functions through the C++ interface to enable or disable system SSL certificate usage when establishing a secure connection.

## v5.1.6
August 05 2025

#### Fixed
- Fixed deadlock for sync polling via `last_result`. Fixed the following issues reported by [@lucast-broadsign](https://github.com/lucast-broadsign): [#222](https://github.com/pubnub/c-core/issues/222).

## v5.1.5
July 28 2025

#### Fixed
- Define sleep function for Windows builds.

#### Modified
- Guard `unistd` inclusion with platform check.

## v5.1.4
July 22 2025

#### Fixed
- Fix bug that UTF8 characters used in some end points were breaking the request format.

## v5.1.3
July 15 2025

#### Fixed
- Fixed memory leak when calling pubnub_free on an initialized PubNub object.
- Fixed socket leak when calling pubnub_free on a PubNub object with an open connection.
- Fixed socket leak when publishing using a context with use_http_keep_alive = 0.
- Fixed crash due to double-free when calling pubnub_free after pbpal_handle_socket_condition encounters a socket error. Fixed the following issues reported by [@blake-spangenberg](https://github.com/blake-spangenberg): [#221](https://github.com/pubnub/c-core/issues/221).

Thank you @blake-spangenberg for your contribution!

## v5.1.2
July 08 2025

#### Modified
- Use recursive semaphore for `mutex` lock and unlock in `pbpal_mutex.h`.

## v5.1.1
June 26 2025

#### Fixed
- Fix issue because of which it was impossible for sync PubNub context version to cancel operation awaited in secondary thread.

#### Modified
- Fix the code for which the compiler emitted warnings during the build for `mbedTLS` and `ESP_PLATFORM=1`. Fixed the following issues reported by [@blake-spangenberg](https://github.com/blake-spangenberg): [#213](https://github.com/pubnub/c-core/issues/213).

## v5.1.0
June 19 2025

#### Added
- Add functions which allow to enable and disable "smart heartbeat" behavior for automatic heartbeat: `pubnub_enable_smart_heartbeat` and `pubnub_disable_smart_heartbeat`.
- Add `pubnub_last_publish_timetoken` function to retrieve recently published message high precision timetoken.

#### Fixed
- Fix issue which caused deadlock on secondary thread and as result heartbeat stop.
- Fix signature of `pbntf_init_callback` and its usage in Windows dedicated code.

## v5.0.3
June 17 2025

#### Fixed
- Fixed wrong string copy if multiple channels(groups) are provided for `pubnub_set_state`. Note that using `memcpy` instead of `strncpy` is used intentionally because of the ESP support.
- Fixed crash when double comma is provided to `pubnub_set_state` as a channels(groups).
- Fixed wrong check if the reallocation is required in `pubnub_set_state`.
- Removed additional allocation of memory for temporary data.
- Changed the amount of bytes allocated based on the provided parameters instead of hardcoded values.

## v5.0.2
June 02 2025

#### Fixed
- Fix `pubnub_reconnect` and `pubnub_disconnect` not to print an error when called within incorrect subscription state. Warning will be printed instead and function won't execute further.

## v5.0.1
May 26 2025

#### Fixed
- Fix crashes that could sometimes happen during unsubscribe due to calling `strlen` on null pointers.
- Fix `pubnub_fetch_history` function when used with crypto api. Change `PUBNUB_MAX_URL_PARAMS` to 12.
- Fix the issue that was causing memory fragmentation fault at the moment of the next automated heartbeat call.

## v5.0.0
April 03 2025

#### Added
- Add `PUBNUB_NTF_RUNTIME_SELECTION` flag that allows to select API type at runtime.
- Introduce `void*` parameter for user data in listeners to let callbacks keep context on demand.

WARNING: Release contains breaking changes!

## v4.19.1
April 02 2025

#### Fixed
- Fix the issue that there was an assertion when using App Context functions with `limit` set to 100.

## v4.19.0
March 19 2025

#### Added
- Add the ability to set `timetoken` (for message catchup) in `pubnub_subscribe_v2_options` which is used with `pubnub_subscribe_v2`.

#### Fixed
- Fix issue which was source of segmentation fault when tried to access memory after it has been freed.

## v4.18.1
February 11 2025

#### Fixed
- Fix issue because of which `signature` value in query has been truncated.

## v4.18.0
February 06 2025

#### Added
- Add `status` and `type` support for channel and uuid metadata objects state update API.

## v4.17.0
January 16 2025

#### Added
- Add possibility to replace default log function with a callback provided by the user.

## v4.16.1
January 09 2025

#### Fixed
- Remove the `user_id` length restriction for dynamically allocated memory for it.

#### Modified
- Configure `try_compile` when building a static library.

## v4.16.0
December 25 2024

#### Added
- Additional flags for C/CPP can be set with: `USER_C_FLAGS` / `USER_CXX_FLAGS`.

#### Fixed
- Fix because of which one of the source files has been missed for Windows.
- Fix issue with unsupported concatenation of sources files / definitions (`+=`).

#### Modified
- Refactor our `Makefiles` from different folders and platforms to use `include` directives to include shared definitions, flags, source files.

## v4.15.0
November 25 2024

#### Added
- Add custom message type support for the following APIs: publish, signal, share file, subscribe and history.
- Add `pubnub_set_ipv4_connectivity` and `pubnub_set_ipv6_connectivity` to `pubnub_coreapi` to switch preferred connectivity protocol.

#### Fixed
- Make sure that in case of connection close (including because of error) proxy context object will be reset.

## v4.14.1
October 24 2024

#### Fixed
- Fix CMakeLists to build correctly on Windows.

#### Modified
- Prepare CMakeLists to support builds for Arm64 architecture.

## v4.14.0
October 15 2024

#### Added
- Add core Event Engine implementation with the required set of types and methods.
- Add Subscribe Event Engine built atop of the core Event Engine implementation.
- Add the following entities: channel, channel group, uuid and channel metadata objects.
- Add objects to manage subscriptions and provides interface for update listeners.
- Add new event listeners, which make it possible to add listeners to a specific entity or group of entities (though subscription and subscription set).
- Added ability to configure automated retry policies for failed requests.

## v4.13.1
September 05 2024

#### Fixed
- Removed additional null byte character.

## v4.13.0
August 09 2024

#### Added
- Add `delete message` API support to the advanced history module.

## v4.12.3
August 05 2024

#### Fixed
- Add the missing `ttl` parameter to the `pubnub_publish_options` for extended `publish` configuration.

## v4.12.2
August 05 2024

#### Fixed
- Fixed custom `bool` type for CMake builds.

## v4.12.1
August 05 2024

#### Fixed
- Fix query values for boolean flags for history endpoint (`include meta`, `include uuid`, `include message type` and `reverse`).

## v4.12.0
July 29 2024

#### Added
- Added `filter` and `sort` parameters to be closer to the other SDKs with object API.
- Configurable `bool` type.

#### Fixed
- Missing features needed for grant token API in CMakeLIsts.txt.

## v4.11.2
July 15 2024

#### Fixed
- Added missing subscribe v2 crypto implementation.

## v4.11.1
June 28 2024

#### Fixed
- Fixed `cmake` build for not ESP32 builds.

## v4.11.0
June 27 2024

#### Added
- Provided support for ESP32 devices via ESP-IDF framework.
- Provided support for MBedTLS library used within esp32 platform.

#### Modified
- Replace `strncpy` with `strcpy` in blocks where it is safer to be used.

## v4.10.0
June 14 2024

#### Added
- Added possibility to use strings in actions API.

#### Modified
- `pubnub_action_type` enum has been deprecated.



## v4.9.1
March 26 2024

#### Fixed
- Fix too small amount of memory allocated for aes cbc algorithm in some cases.

#### Modified
- Add possibility to include address sanitizer in build via CMake.

## v4.9.0
January 08 2024

#### Added
- Provide CMake support.
- Adjust `build.cs` unreal engine file for CMake build.

## v4.8.0
December 07 2023

#### Added
- Add `#if` switches into files that are related to PubNub features to not rely only on makefiles. [Be careful when update. It's not a breaking change at all but might fail build for custom makefiles!].

## v4.7.1
November 23 2023

#### Fixed
- Handle unencrypted message while getting messages with crypto.

## v4.7.0
November 20 2023

#### Added
- Provided `PUBNUB_EXTERN` macro to extern C functions.

## v4.6.2
November 14 2023

#### Fixed
- Fix `pubnub_free()` function on not initialised PubNub that can cause exceptions/undefined behaviours.

## v4.6.1
November 08 2023

#### Fixed
- Provide missing `publish()` function overload for QT wrapper that allows set publish related options.

## v4.6.0
October 30 2023

#### Added
- Add the `PUBNUB_QT_MOVE_TO_THREAD` flag as default to give users the opportunity to manage threads by themselves.

#### Fixed
- Move `pubnub_qt` into QT main thread by default to be sure that timers will be run in it.

## v4.5.0
October 16 2023

#### Added
- Update the crypto module structure and add enhanced AES-CBC cryptor.

#### Fixed
- Improved security of crypto implementation by increasing the cipher key entropy by a factor of two.
- Fixed missing return from failed `pbaes256_decrypt_alloc()` function.

## v4.4.0
September 28 2023

#### Added
- Provide module files to integrate SDK with Unreal Enigne.

## v4.3.0
July 24 2023

#### Added
- Add `publisher` field into `pubnub_v2_message`.

#### Fixed
- Fixed `flags` and `region` values that always equaled `0`.

## v4.2.2
May 24 2023

#### Fixed
- Conditionally use of using newest openssl API Ipv4 parsing is needed for working with proxy. Include object file with that function for proxy builds.

#### Modified
- Use newest openssl API.

## v4.2.1
April 26 2023

#### Modified
- Conditionally use `sha256` when build is linked with OpenSSL 3+ version.

## v4.2.0
February 07 2023

#### Added
- Updated QT to version `6.*`.

#### Fixed
- Fixed not building QT module.
- Align QT module with current SDK state.

#### Modified
- Removed some states, classes and structs that aren't currently used.

## v4.1.0
January 16 2023

#### Added
- Added pubnub_set_state_ex to support heartbeat.

#### Fixed
- Removed state param from subscribe request.
- Added state param to hearbeat request.

## v4.0.6
December 14 2022

#### Fixed
- Fixed hanging allocated memory after error in `parse_token` by cleaning the result memory on `cbor` error.

#### Modified
- Implemented more tests for `pubnub_token_parse` function to increase confidence about that function.
- Refactored implementation of some tests' setups.

## v4.0.5
December 02 2022

#### Fixed
- Fixed compilation error for MSVC in `pubnub_parse_token` function.

## v4.0.4
November 25 2022

#### Fixed
- Fixed crashing parsing token for not valid values by logging an error and returning `NULL`.

## v4.0.3
November 17 2022

#### Fixed
- Fixed wrong pointer reallocation in string concatenation.
- Fixed allocation counter that was not taking to the account recursed allocations.

## v4.0.2
November 15 2022

#### Fixed
- Improved accuracy of the base64 encoding size what fixes buffer underflow in encryption module.
- Fixed undefined behaviours in `pubnub_encrypt_decrypt_iv_sample.c` by including some additional checks and variable initialisations.

#### Modified
- Made same base for encrypt functions what makes codes easier to understand and maintain.

## v4.0.1
November 08 2022

#### Fixed
- `ERR_load_BIO_strings()` is deprecated in OpenSSL 3.0. Low-level encoding primitives are also deprecated. `EVP_EncodeBlock()` is available in all currently supported OpenSSL releases.

## v4.0.0
November 02 2022

#### Added
- Add `user_id` configuration option that deprecates `uuid` ones.
- BREAKING CHANGES: now `user_id` (old `uuid`) is a required property!.

## v3.5.2
October 11 2022

#### Fixed
- Fix memory leak in cpp `parse_token` method.
- Fix buffer overflow in core `pubnub_parse_token` function for some cases.
- Fix buffer overflow in core `pubnub_encrypt` function for randomized initial vector.

## v3.5.1
September 22 2022

#### Fixed
- Fix wrong parsing uuid in parse_token.
- Fix case sensitive header check.

## v3.5.0
September 08 2022

#### Added
- Implemented Fetch History.

## v3.4.3
July 05 2022

#### Fixed
- Removed extra parenthesis in get_dns_ip function code.
- Added uuid query param to history, set/get state, wherenow, channel-group operations.

## v3.4.2
April 25 2022

#### Fixed
- Handle state for subscribe and resubscribe.

## v3.4.1
March 09 2022

#### Fixed
- Support system name servers in async DNS client.
- Fix multiple memory safety and leak issues.
- Fix slash char encoding for pnsdk.

## v3.4.0
January 11 2022

#### Added
- Add token permissions revoke functionality.

#### Fixed
- Remove body from `signature` calculation for requests with DELETE HTTP method.

#### Modified
- Update `.pubnub.yml` file with access token revoke and secret key all access.

## v3.3.2
January 10 2022

#### Fixed
- Filter-expr query param typo.

## v3.3.1
January 05 2022

#### Fixed
- Encode = (equal) sign for filter expression.

## [v3.3.0](https://github.com/pubnub/c-core/releases/tag/v3.3.0)
October 11 2021

[Full Changelog](https://github.com/pubnub/c-core/compare/v3.2.0...v3.3.0)

- Implemented PAMv3 support. 
- Handle subscribe error for empty channel-group. 


