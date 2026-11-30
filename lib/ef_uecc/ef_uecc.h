// micro-ecc (kmackay/micro-ecc 1.0.0, BSD 2-clause: vendor/LICENSE.txt) with every public
// symbol prefixed ef_: NimBLE carries tinycrypt, which defines the same uECC_* names.
// Only secp160r1 is compiled in (the EcoFlow BLE handshake curve).
#pragma once
#define uECC_SUPPORTS_secp160r1 1
#define uECC_SUPPORTS_secp192r1 0
#define uECC_SUPPORTS_secp224r1 0
#define uECC_SUPPORTS_secp256r1 0
#define uECC_SUPPORTS_secp256k1 0
#define uECC_SUPPORT_COMPRESSED_POINT 0
#define uECC_compress ef_uECC_compress
#define uECC_compute_public_key ef_uECC_compute_public_key
#define uECC_curve_private_key_size ef_uECC_curve_private_key_size
#define uECC_curve_public_key_size ef_uECC_curve_public_key_size
#define uECC_decompress ef_uECC_decompress
#define uECC_get_rng ef_uECC_get_rng
#define uECC_make_key ef_uECC_make_key
#define uECC_secp160r1 ef_uECC_secp160r1
#define uECC_secp192r1 ef_uECC_secp192r1
#define uECC_secp224r1 ef_uECC_secp224r1
#define uECC_secp256k1 ef_uECC_secp256k1
#define uECC_secp256r1 ef_uECC_secp256r1
#define uECC_set_rng ef_uECC_set_rng
#define uECC_shared_secret ef_uECC_shared_secret
#define uECC_sign ef_uECC_sign
#define uECC_sign_deterministic ef_uECC_sign_deterministic
#define uECC_valid_point ef_uECC_valid_point
#define uECC_valid_public_key ef_uECC_valid_public_key
#define uECC_verify ef_uECC_verify
#include "vendor/uECC.h"
