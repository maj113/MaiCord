#!/usr/bin/env python3
"""Runs the Android crypto and TLS tests (libmaicord_crypto_tests.so) on one device or emulator.

    python tests/platform/crypto/run_crypto_tests_android.py <build>/libmaicord_crypto_tests.so

It packages the library as a NativeActivity APK, serves TLS on this machine and runs the test, which reads its result
from logcat (tag MaiCord, "[test]" lines). The device is ANDROID_SERIAL, or the only one adb lists. Needs adb, aapt2,
zipalign and apksigner (ANDROID_HOME, default C:/Android), keytool and openssl from PATH.

The servers listen on 127.0.0.1 and reach the device through `adb reverse`, so the test needs no internet. Every
certificate names maicord.test, the name the test connects to, except the wrong-host one. The APK trusts the test CA
through its network security configuration (with the system's CAs), so the certificate it serves passes and each fault
is the only fault of its certificate:
    8441  good: signed by the test CA, ALPN http/1.1; GET /bulk sends 8,000,000 bytes, any other path "ok"
    8442  expired (2000-2001), signed by the test CA
    8443  issued to other.test, signed by the test CA
    8444  self-signed
    8445  signed by a CA the APK does not trust (the chain includes that CA)
    8449  nothing listens: the connection is refused
"""
import argparse, os, pathlib, shutil, socket, ssl, subprocess, sys, tempfile, threading, time, zipfile

PACKAGE = "io.github.maj113.maicord.cryptotests"
PORTS = {"good": 8441, "expired": 8442, "wrong_host": 8443, "self_signed": 8444, "untrusted_root": 8445}
DATES = ("20000101000000Z", "20991231235959Z")
MANIFEST = f"""<?xml version="1.0" encoding="utf-8"?>
<manifest xmlns:android="http://schemas.android.com/apk/res/android" package="{PACKAGE}">
    <uses-permission android:name="android.permission.INTERNET" />
    <application android:hasCode="false" android:extractNativeLibs="false" android:allowBackup="false"
        android:label="MaiCord crypto tests" android:networkSecurityConfig="@xml/network_security_config">
        <activity android:name="android.app.NativeActivity" android:exported="true">
            <meta-data android:name="android.app.lib_name" android:value="maicord_crypto_tests" />
            <intent-filter>
                <action android:name="android.intent.action.MAIN" />
                <category android:name="android.intent.category.LAUNCHER" />
            </intent-filter>
        </activity>
    </application>
</manifest>
"""
SECURITY_CONFIG = """<?xml version="1.0" encoding="utf-8"?>
<network-security-config>
    <base-config>
        <trust-anchors>
            <certificates src="system" />
            <certificates src="@raw/maicord_test_ca" />
        </trust-anchors>
    </base-config>
</network-security-config>
"""


def run(*command, **options):
    return subprocess.run([str(part) for part in command], check=True, **options)


def openssl(*arguments):
    run("openssl", *arguments, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def certificates(folder):
    """The test CA, a second CA and one key and certificate chain per server (PORTS) in `folder`."""
    def authority(name, subject):
        openssl("req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1", "-nodes",
                "-keyout", folder / f"{name}.key", "-out", folder / f"{name}.pem", "-subj", f"/CN={subject}",
                "-not_before", DATES[0], "-not_after", DATES[1],
                "-addext", "basicConstraints=critical,CA:true", "-addext", "keyUsage=critical,keyCertSign,cRLSign")

    def leaf(name, issuer, host, dates=DATES):
        extensions = folder / f"{name}.ext"
        extensions.write_text(f"subjectAltName=DNS:{host}\nbasicConstraints=critical,CA:false\n"
                              "keyUsage=critical,digitalSignature\nextendedKeyUsage=serverAuth\n")
        openssl("req", "-new", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1", "-nodes",
                "-keyout", folder / f"{name}.key", "-out", folder / f"{name}.csr", "-subj", f"/CN={host}")
        openssl("x509", "-req", "-in", folder / f"{name}.csr", "-CA", folder / f"{issuer}.pem",
                "-CAkey", folder / f"{issuer}.key", "-out", folder / f"{name}.pem", "-not_before", dates[0],
                "-not_after", dates[1], "-extfile", extensions)

    authority("ca", "MaiCord Test CA")
    authority("other_ca", "MaiCord Untrusted CA")
    leaf("good", "ca", "maicord.test")
    leaf("expired", "ca", "maicord.test", ("20000101000000Z", "20010101000000Z"))
    leaf("wrong_host", "ca", "other.test")
    leaf("untrusted_root", "other_ca", "maicord.test")
    (folder / "untrusted_root.pem").write_text((folder / "untrusted_root.pem").read_text() +
                                                 (folder / "other_ca.pem").read_text())
    openssl("req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1", "-nodes",
            "-keyout", folder / "self_signed.key", "-out", folder / "self_signed.pem", "-subj", "/CN=maicord.test",
            "-not_before", DATES[0], "-not_after", DATES[1], "-addext", "subjectAltName=DNS:maicord.test")


def serve(name, folder):
    """Serves PORTS[name] until the process ends: a GET of /bulk gets 8,000,000 bytes, any other request "ok"."""
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(folder / f"{name}.pem", folder / f"{name}.key")
    context.set_alpn_protocols(["http/1.1"])
    listener = socket.create_server(("127.0.0.1", PORTS[name]))

    def answer(connection):
        try:
            with context.wrap_socket(connection, server_side=True) as stream:
                request = b""
                while b"\r\n\r\n" not in request:
                    data = stream.recv(4096)
                    if not data:
                        return
                    request += data
                body = b"\xa5" * 8_000_000 if request.startswith(b"GET /bulk ") else b"ok"
                stream.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: %d\r\nConnection: close\r\n\r\n" % len(body))
                stream.sendall(body)
        except (OSError, ssl.SSLError):
            pass  # the client refused the certificate, or closed early

    def accept():
        while True:
            connection, _ = listener.accept()
            threading.Thread(target=answer, args=(connection,), daemon=True).start()

    threading.Thread(target=accept, daemon=True).start()


def release_trust_faults(repository):
    """Where the release APK's sources (android/: its manifest and resources) change whom TLS trusts. Only this
    runner's test APK may: the client must trust the platform's CAs alone, so its manifest names no
    networkSecurityConfig and no resource holds trust anchors (src="user" or a certificate of its own)."""
    root = repository / "android"
    faults = []
    for path in sorted(root.rglob("*.xml")) if root.is_dir() else []:
        text = path.read_text(encoding="utf-8", errors="replace")
        if "networkSecurityConfig" in text or "<trust-anchors" in text or "<certificates" in text:
            faults.append(path.relative_to(repository).as_posix())
    return faults


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("library", type=pathlib.Path, help="libmaicord_crypto_tests.so")
    parser.add_argument("--timeout", type=int, default=600, help="seconds to wait for the test's result")
    arguments = parser.parse_args()
    faults = release_trust_faults(pathlib.Path(__file__).resolve().parents[3])
    if faults:
        sys.exit("FAIL the release APK must trust the platform's CAs alone; these change it: " + ", ".join(faults))
    sdk = pathlib.Path(os.environ.get("ANDROID_HOME", "C:/Android"))
    tools = max((sdk / "build-tools").iterdir())
    platform = max((sdk / "platforms").iterdir(), key=lambda path: int("".join(filter(str.isdigit, path.name)) or 0))
    adb = shutil.which("adb") or str(sdk / "platform-tools" / "adb")
    script = ".bat" if os.name == "nt" else ""
    devices = [line.split("\t")[0] for line in run(adb, "devices", capture_output=True, text=True).stdout.splitlines()
               if line.endswith("\tdevice")]
    serial = os.environ.get("ANDROID_SERIAL") or (devices[0] if len(devices) == 1 else None)
    if not serial:
        sys.exit(f"Set ANDROID_SERIAL: the test runs on one device, and adb lists {len(devices)}.")
    device = [adb, "-s", serial]

    work = pathlib.Path(tempfile.mkdtemp(prefix="maicord-crypto-tests-"))
    try:
        certificates(work)
        resources = work / "res"
        (resources / "xml").mkdir(parents=True)
        (resources / "raw").mkdir()
        (resources / "xml" / "network_security_config.xml").write_text(SECURITY_CONFIG)
        shutil.copy(work / "ca.pem", resources / "raw" / "maicord_test_ca.pem")
        (work / "AndroidManifest.xml").write_text(MANIFEST)
        run(tools / "aapt2", "compile", "--dir", resources, "-o", work / "resources.zip")
        run(tools / "aapt2", "link", "-o", work / "unaligned.apk", "--manifest", work / "AndroidManifest.xml",
            "-I", platform / "android.jar", "--min-sdk-version", "33", "--target-sdk-version", "36",
            work / "resources.zip")
        with zipfile.ZipFile(work / "unaligned.apk", "a") as apk:
            apk.write(arguments.library, "lib/arm64-v8a/libmaicord_crypto_tests.so", compress_type=zipfile.ZIP_STORED)
        run(tools / "zipalign", "-f", "-P", "16", "4", work / "unaligned.apk", work / "aligned.apk")
        run("keytool", "-genkeypair", "-keystore", work / "test.keystore", "-storepass", "android", "-keypass",
            "android", "-alias", "test", "-dname", "CN=MaiCord tests", "-keyalg", "EC", "-validity", "2",
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        run(str(tools / f"apksigner{script}"), "sign", "--ks", work / "test.keystore", "--ks-pass", "pass:android",
            "--min-sdk-version", "33", "--v1-signing-enabled", "false", "--v4-signing-enabled", "false",
            "--out", work / "tests.apk", work / "aligned.apk", stderr=subprocess.DEVNULL, shell=os.name == "nt")

        for name in PORTS:
            serve(name, work)
            run(*device, "reverse", f"tcp:{PORTS[name]}", f"tcp:{PORTS[name]}", stdout=subprocess.DEVNULL)
        # A fresh install, so the first run makes the master key and the second opens it in a new process.
        subprocess.run([*device, "uninstall", PACKAGE], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        run(*device, "install", work / "tests.apk", stdout=subprocess.DEVNULL)
        passed = True
        for attempt in (1, 2):
            run(*device, "logcat", "-c")
            run(*device, "shell", "am", "start", "-W", "-n", f"{PACKAGE}/android.app.NativeActivity",
                stdout=subprocess.DEVNULL)
            deadline = time.monotonic() + arguments.timeout
            verdict, lines = None, []
            while verdict is None and time.monotonic() < deadline:
                time.sleep(2)
                lines = run(*device, "logcat", "-d", "-s", "MaiCord", capture_output=True, text=True,
                            encoding="utf-8", errors="replace").stdout.splitlines()
                verdict = next((line for line in lines if "maicord_crypto_android" in line), None)
            print(f"=== run {attempt}")
            for line in lines:
                if "MaiCord" in line:
                    print(line[line.index("MaiCord"):])
            if verdict is None:
                print("FAIL the test gave no result in time")
            if attempt == 2 and not any("previous_run_blob=opened" in line for line in lines):
                print("FAIL the second run did not open the blob of the first")
                passed = False
            passed = passed and verdict is not None and "PASS" in verdict
            # The test ends its process; the next start must not find it still exiting.
            run(*device, "shell", "am", "force-stop", PACKAGE)
        return 0 if passed else 1
    finally:
        subprocess.run([*device, "uninstall", PACKAGE], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        subprocess.run([*device, "reverse", "--remove-all"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
