# Cryptography and export

Which methods are used.

> **Status:** draft for version 0.0.0. Nobody outside the project has examined how these methods are used.

## Methods

| For | Method |
|---|---|
| Checksums | SHA-256, CRC-32 |
| Signatures | Ed25519; ML-DSA-87 for seals and the network |
| Encryption | ChaCha20-Poly1305, AES-256-GCM |
| Agreeing on keys | X25519 with ML-KEM-768 for connections; ML-KEM-1024 for receivers of files |
| From a password to a key | Argon2id; Argon2d on request |
| Deriving keys | HMAC and HKDF with SHA-256 |
| Random numbers | the operating system |

ML-DSA and ML-KEM are standards of NIST (FIPS 204 and FIPS 203) that are meant to withstand quantum computers.

## Where they come from

No method was invented here. The code comes from OpenSSL, from mlkem-native and mldsa-native, from the reference implementation of Argon2, and for safe files from Rust packages. **How they are put together** in seals and in the network protocol is Vcol's own.

Vcol has no certificate, such as FIPS 140.

## Export rules

Vcol contains strong encryption. Some countries limit its import, export or use. Whoever passes Vcol on, or takes it to another country, has to know the rules there. This documentation does not answer whether they are met.

---

[Back to the overview](README.md)
