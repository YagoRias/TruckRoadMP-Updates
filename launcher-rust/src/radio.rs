// TruckRoadMP In-Game Live Cabin Radio Stream Installer (live_streams.sii)
// Enables Turkish & International Internet Live Streams in Euro Truck Simulator 2 & ATS
// Activated in-game by pressing the 'R' cabin radio key

use std::fs;
use std::path::PathBuf;

pub struct RadioStation {
    pub url: &'static str,
    pub name: &'static str,
    pub genre: &'static str,
    pub lang: &'static str,
    pub bitrate: u32,
}

pub const DEFAULT_STATIONS: &[RadioStation] = &[
    RadioStation {
        url: "http://radyo.powerapp.com.tr/powerturk/mpeg/icecast.audio",
        name: "Power Türk (En İyiler)",
        genre: "Türkçe Pop",
        lang: "TR",
        bitrate: 128,
    },
    RadioStation {
        url: "http://kralfm.turkhosted.com/kralfm.mp3",
        name: "Kral FM (Damar & Arabesk)",
        genre: "Arabesk / Damar",
        lang: "TR",
        bitrate: 128,
    },
    RadioStation {
        url: "http://bestfm.listenpowerapp.com/bestfm/mpeg/icecast.audio",
        name: "Best FM (Hit Müzik)",
        genre: "Karma Hit",
        lang: "TR",
        bitrate: 128,
    },
    RadioStation {
        url: "http://superfm.listenpowerapp.com/superfm/mpeg/icecast.audio",
        name: "Süper FM (Hareketli Pop)",
        genre: "Pop Müzik",
        lang: "TR",
        bitrate: 128,
    },
    RadioStation {
        url: "http://slowturk.listenpowerapp.com/slowturk/mpeg/icecast.audio",
        name: "Slow Türk (Aşk Şarkıları)",
        genre: "Slow Pop",
        lang: "TR",
        bitrate: 128,
    },
    RadioStation {
        url: "http://fenomen.listenpowerapp.com/fenomen/mpeg/icecast.audio",
        name: "Radyo Fenomen (Hit Müzik)",
        genre: "Yabancı Pop",
        lang: "TR",
        bitrate: 128,
    },
    RadioStation {
        url: "http://turkmedya.radyotvonline.net/alemfmaac",
        name: "Alem FM (En İyi Şarkılar)",
        genre: "Türkçe Pop",
        lang: "TR",
        bitrate: 128,
    },
    RadioStation {
        url: "https://listen.truckers.fm/live",
        name: "TruckersFM (Simülasyon Radyosu)",
        genre: "Simulation / Variety",
        lang: "EN",
        bitrate: 192,
    },
    RadioStation {
        url: "https://stream.simulatorradio.com/stream.mp3",
        name: "Simulator Radio (Top Hits)",
        genre: "Electronic / Pop",
        lang: "EN",
        bitrate: 320,
    },
    RadioStation {
        url: "http://stream.eurotruckradio.com:8000/live",
        name: "Euro Truck Radio",
        genre: "Trucking Country & Pop",
        lang: "EN",
        bitrate: 128,
    },
];

pub fn generate_live_streams_sii(stations: &[RadioStation]) -> String {
    let mut out = String::new();
    out.push_str("SiiNunit\n{\nlive_stream_def : _nameless.stream {\n");
    out.push_str(&format!(" stream_data: {}\n", stations.len()));

    for (idx, st) in stations.iter().enumerate() {
        out.push_str(&format!(
            " stream_data[{}]: \"{}|{}|{}|{}|{}|1\"\n",
            idx, st.url, st.name, st.genre, st.lang, st.bitrate
        ));
    }

    out.push_str("}\n}\n");
    out
}

pub fn get_ets2_documents_dir() -> Option<PathBuf> {
    if let Ok(userprofile) = std::env::var("USERPROFILE") {
        let p = PathBuf::from(userprofile).join("Documents").join("Euro Truck Simulator 2");
        if !p.exists() {
            let _ = fs::create_dir_all(&p);
        }
        Some(p)
    } else {
        None
    }
}

pub fn get_ats_documents_dir() -> Option<PathBuf> {
    if let Ok(userprofile) = std::env::var("USERPROFILE") {
        let p = PathBuf::from(userprofile).join("Documents").join("American Truck Simulator");
        if !p.exists() {
            let _ = fs::create_dir_all(&p);
        }
        Some(p)
    } else {
        None
    }
}

pub fn install_live_streams() -> serde_json::Value {
    let sii_content = generate_live_streams_sii(DEFAULT_STATIONS);
    let mut installed_paths = Vec::new();

    if let Some(ets2_doc) = get_ets2_documents_dir() {
        let file_path = ets2_doc.join("live_streams.sii");
        if fs::write(&file_path, sii_content.as_bytes()).is_ok() {
            installed_paths.push(file_path.to_string_lossy().to_string());
        }
    }

    if let Some(ats_doc) = get_ats_documents_dir() {
        let file_path = ats_doc.join("live_streams.sii");
        if fs::write(&file_path, sii_content.as_bytes()).is_ok() {
            installed_paths.push(file_path.to_string_lossy().to_string());
        }
    }

    if !installed_paths.is_empty() {
        serde_json::json!({
            "success": true,
            "stationCount": DEFAULT_STATIONS.len(),
            "paths": installed_paths
        })
    } else {
        serde_json::json!({
            "success": false,
            "error": "Belgelerim klasörü tespit edilemedi"
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_generate_live_streams_sii_syntax() {
        let content = generate_live_streams_sii(DEFAULT_STATIONS);
        assert!(content.starts_with("SiiNunit\n{\nlive_stream_def : _nameless.stream {\n"));
        assert!(content.contains("stream_data: 10"));
        assert!(content.contains("Kral FM"));
        assert!(content.contains("Power Türk"));
        assert!(content.contains("TruckersFM"));
        assert!(content.ends_with("}\n}\n"));
    }
}
