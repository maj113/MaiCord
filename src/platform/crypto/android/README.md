# Android crypto and TLS

The platform's Conscrypt through JNI (owner decision D2), behind the same headers as CNG and OpenSSL. `java.hpp` holds the
framework classes and methods and the rules of the JNI calls.

| Interface | Android |
| --- | --- |
| `net/tls_client.hpp` | `javax.net.ssl.SSLEngine` from `SSLContext.getDefault()` ([`src/platform/net/android/tls_client.cpp`](../../net/android/tls_client.cpp)) |
| `hkdf_sha256.hpp`, `hash_stream.hpp` | `MessageDigest` "SHA-256"/"MD5", `Mac` "HmacSHA256" |
| `p256.hpp` | `KeyFactory`, `KeyAgreement` "ECDH", `Signature` "NONEwithECDSA" |
| `remote_auth_crypto.hpp` | `KeyPairGenerator` "RSA", `Cipher` "RSA/ECB/OAEPPadding" (SHA-256, MGF1-SHA-256) |
| `secure_buffer.hpp` | the Linux file (`linux/secure_buffer.cpp`) with the master key sealed by the Android Keystore (`keystore.cpp`) |
| `random.hpp` | `getrandom`, the Linux file |
| `aes_gcm.hpp`, `xchacha20_poly1305.hpp` | in-house, as on Windows: they run per media frame and per voice packet |

- **TLS.** `SSLEngine` checks the chain against the platform trust store and the host name, and sends the host as SNI.
  `tls_client.cpp` describes the buffers and records; Conscrypt's `SSLEngineResult` is the only Java object of a record
  (1 per decrypt, 2 per encrypt, measured with `android.os.Debug` allocation counting).
- **Per-call cost.** A JNI round trip is about 1.5 us on the mc37 emulator (arm64 under translation), a 64-byte SHA-256
  7 us and an HMAC 22 us. No caller hashes per message or per frame (the voice key ratchet derives a key per 2^24
  frames, MLS per commit, the rest once per file or start), so none needs an in-house version. ChaCha20-Poly1305 does
  (per voice packet: 2.7 us in-house against 21 us through Conscrypt for 1,200 bytes).
- **Key storage.** The key file `account-secret.key` holds "MCKA" and the master key sealed with AES-256-GCM under the
  non-exportable Keystore key `maicord-master-key` (`keystore.hpp`). The opened key stays in a secure buffer for the
  process: a Keystore call crosses to the keystore service (2.3 ms each on the emulator; on a phone the TEE). The blobs
  are the Linux ones. The Keystore key does not leave the device, so the app's manifest keeps
  `android:allowBackup="false"`: a restored key file could not be opened.
- **Java heap copies.** Key bytes handed to Java (`SecretKeySpec`, the `BigInteger` of an imported P-256 scalar, an RSA
  plaintext) are wiped in the arrays MaiCord made, but the copies the Java classes keep stay on the heap until the
  collector reuses the memory.

## Tests

`MaiCordCryptoTests` (`rules/android.txt`, built on request) is a NativeActivity library that runs the
vectors of `tests/platform/crypto` the Windows and Linux suites share, the remote-auth key against Conscrypt as the
sender, the user-bound blobs (a blob of the previous run must open) and the TLS client. It writes `files/test.log` and
the same lines to logcat (tag `MaiCord`, `[test]`), then ends the process with its status.

`python tests/platform/crypto/run_crypto_tests_android.py <build>/libmaicord_crypto_tests.so` runs it on
`ANDROID_SERIAL` (or the one device adb lists): it packages the APK, serves TLS on this machine through `adb reverse`
(no internet) and starts the test twice. The servers make the certificates at each run: one the APK trusts through its
network security configuration (a test CA), and one for each fault (expired, another host, self-signed, a CA the APK
does not trust), each with no other fault. A fault must fail the handshake with a Java exception; a closed port must be
a connection failure, never a certificate result. `adb shell setprop debug.checkjni 1` before the run turns on ART's
JNI checks.
