#pragma once
// Public key used to verify firmware updates (ECDSA P-256 / SHA-256). The private key is NOT in the repo.
static const char OTA_PUBKEY_PEM[] =
    "-----BEGIN PUBLIC KEY-----\n"
    "MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAEzi+LiMZtu2huvcowFLDvzsjP6Flk\n"
    "8hZrsre1PIS9HZO9p5pkQkyX4BhKgyuJnYwSk4sw7Tu/W0CYLiCtecz5RA==\n"
    "-----END PUBLIC KEY-----\n";
