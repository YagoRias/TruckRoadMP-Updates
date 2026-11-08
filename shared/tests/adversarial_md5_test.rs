// Adversarial Security & Boundary Testing for RFC 1321 MD5 Implementation
use truckroad_shared::crypto::{hex_encode, md5, md5_file, Md5Hasher};

#[test]
fn test_rfc1321_official_vectors() {
    let test_cases = [
        ("", "d41d8cd98f00b204e9800998ecf8427e"),
        ("a", "0cc175b9c0f1b6a831c399e269772661"),
        ("abc", "900150983cd24fb0d6963f7d28e17f72"),
        ("message digest", "f96b697d7cb7938d525a2f31aaf161d0"),
        ("abcdefghijklmnopqrstuvwxyz", "c3fcd3d76192e4007dfb496cca67e13b"),
        (
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789",
            "d174ab98d277d9f5a5611c2c9f419d9f",
        ),
        (
            "12345678901234567890123456789012345678901234567890123456789012345678901234567890",
            "57edf4a22be3c955ac49da2e2107b67a",
        ),
    ];

    for (input, expected) in test_cases {
        let digest = md5(input.as_bytes());
        assert_eq!(
            hex_encode(&digest),
            expected,
            "Failed RFC 1321 test vector for input '{}'",
            input
        );
    }
}

#[test]
fn test_boundary_sizes_uniform_pattern() {
    let test_cases = [
        (0, "d41d8cd98f00b204e9800998ecf8427e"),
        (1, "7fc56270e7a70fa81a5935b72eacbe29"),
        (55, "e38a93ffe074a99b3fed47dfbe37db21"),
        (56, "a2f3e2024931bd470555002aa5ccc010"),
        (63, "5f1c4bb2970471a5c75b7ba1dc9ee3ed"),
        (64, "d289a97565bc2d27ac8b8545a5ddba45"),
        (65, "162b6d6eb17cd9da55f95f8c73a32dda"),
        (119, "4f428c9ec478ab46260c143f95b68bd6"),
        (120, "2fc9840470860d0d8e67a2207d15c4c9"),
        (127, "8bd9d049efff74b0a4a4fcb2eb563702"),
        (128, "af35b0d348e5162036e183339d385b0c"),
        (129, "73c804ed1d6216da1c49ea4cded846cc"),
    ];

    for &(len, expected) in &test_cases {
        let data = vec![0x41u8; len];
        let digest = md5(&data);
        assert_eq!(
            hex_encode(&digest),
            expected,
            "Failed boundary size {} for uniform pattern (0x41)",
            len
        );
    }
}

#[test]
fn test_boundary_sizes_sequence_pattern() {
    let test_cases = [
        (55, "6912ee65fff2d9f9ce2508cddf8bcda0"),
        (56, "51fdd1acda72405dfdfa03fcb85896d7"),
        (64, "b2d3f56bc197fd985d5965079b5e7148"),
        (128, "37eff01866ba3f538421b30b7cbefcac"),
        (1000, "cbecbdb0fdd5cec1e242493b6008cc79"),
        (65536, "8f1445bafe2c2095044af7789462f475"),
        (131072, "38a503307786991a982f8ded498b90e0"),
    ];

    for &(len, expected) in &test_cases {
        let data: Vec<u8> = (0..len).map(|i| (i % 256) as u8).collect();
        let digest = md5(&data);
        assert_eq!(
            hex_encode(&digest),
            expected,
            "Failed sequence pattern for length {}",
            len
        );
    }
}

#[test]
fn test_multi_chunk_streaming_permutations() {
    let payload_sizes = [55, 56, 63, 64, 65, 127, 128, 129, 1000, 10000];
    let chunk_sizes = [1, 2, 3, 7, 13, 16, 31, 32, 55, 56, 63, 64, 65, 128, 256, 1024];

    for &p_size in &payload_sizes {
        let data: Vec<u8> = (0..p_size).map(|i| ((i * 31 + 17) % 256) as u8).collect();
        let expected_digest = md5(&data);

        for &chunk_size in &chunk_sizes {
            let mut hasher = Md5Hasher::new();
            for chunk in data.chunks(chunk_size) {
                hasher.update(chunk);
            }
            let streamed_digest = hasher.finalize();
            assert_eq!(
                streamed_digest, expected_digest,
                "Streaming mismatch with payload_size={} and chunk_size={}",
                p_size, chunk_size
            );
        }
    }
}

#[test]
fn test_md5_file_streaming_across_scales() {
    let temp_dir = std::env::temp_dir();
    let test_file = temp_dir.join("truckroad_md5_stream_stress.bin");

    let test_sizes = [0, 1, 55, 56, 64, 128, 1000, 65535, 65536, 131072, 500000];

    for &size in &test_sizes {
        let content: Vec<u8> = (0..size).map(|i| ((i * 7 + 3) % 256) as u8).collect();
        std::fs::write(&test_file, &content).unwrap();

        let file_digest = md5_file(&test_file).expect("md5_file should succeed");
        let memory_digest = md5(&content);

        assert_eq!(
            file_digest, memory_digest,
            "md5_file mismatch for file size {}",
            size
        );
    }

    let _ = std::fs::remove_file(&test_file);
}
