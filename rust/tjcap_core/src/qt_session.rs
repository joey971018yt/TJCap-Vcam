//! QuickTime USB (`Valeria`) streaming session state machine in pure Rust.
//!
//! Manages the sliding-window USB Bulk IN packet stream resynchronization,
//! 4-stage QuickTime handshake (`PING` -> `CWPA`/`HPD1`/`HPA1` -> `AFMT` -> `CVRP`/`NEED`),
//! strict 1-FEED <-> 1-NEED video flow control, AVCC-to-AnnexB conversion with
//! reusable scratch buffer, `EAT!` PCM extraction, graceful stop packets, and
//! X-ray diagnostic telemetry formatting.

use std::time::Instant;

use crate::coremedia::{
    build_asyn_dict_packet, build_asyn_hpa0_packet, build_asyn_hpd0_packet, build_asyn_need_packet,
    build_hpa1_device_info_dict, build_hpd1_device_info_dict, build_ping_packet,
    build_rply_afmt_ok, build_rply_clock_ref, build_rply_cmtime, build_rply_skew,
    build_rply_zero64, convert_avcc_config_to_annexb_into, magic,
    parse_audio_stream_basic_description, parse_sample_buffer_view, parse_string_dict, read_u32_le,
    read_u64_le, AudioStreamBasicDescription, AvcDecoderConfig, CmTime, DictValue,
};

const MAX_PACKET_SIZE: usize = 16 * 1024 * 1024; // 16 MB safety bound
const INITIAL_LOCAL_CLOCK_ID: u64 = 0x0000_7FA6_6CE2_0CB0;

pub const STAGE_STATE_WAITING: u8 = 0;
pub const STAGE_STATE_PASSED: u8 = 1;
pub const STAGE_STATE_FAILED: u8 = 2;

/// POD telemetry snapshot shared cleanly with C++ atomic mirrors and watchdog readers.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct QtSessionTelemetry {
    pub ping_completed: u8,
    pub cwpa_completed: u8,
    pub afmt_completed: u8,
    pub cvrp_completed: u8,
    pub total_rx_bytes: u64,
    pub rx_packets_count: u64,
    pub resync_bytes_skipped: u64,
    pub tx_packets_count: u64,
    pub tx_bytes_count: u64,
    pub tx_fail_count: u64,
    pub feed_packets_count: u64,
    pub feed_parse_fail_count: u64,
    pub video_packets_count: u64,
    pub audio_packets_count: u64,
    pub last_rx_magic: u32,
    pub last_sync_subtype: u32,
    pub last_asyn_subtype: u32,
    pub negotiated_codec: u32,
    pub diag_width: u32,
    pub diag_height: u32,
    pub diag_sps_count: u32,
    pub device_audio_clock_ref: u64,
    pub audio_format: AudioStreamBasicDescription,
}

/// Renders a big-endian FourCC value (e.g. `0x61766331`) as printable ASCII (`"avc1"`).
pub fn fourcc_to_ascii(v: u32) -> String {
    if v == 0 {
        return "none".to_string();
    }
    let mut out = String::with_capacity(4);
    for i in 0..4 {
        let c = ((v >> (24 - 8 * i)) & 0xFF) as u8;
        if (0x20..=0x7E).contains(&c) {
            out.push(c as char);
        } else {
            out.push('.');
        }
    }
    out
}

/// Formats the exact one-line QuickTime X-ray diagnostic summary from a telemetry snapshot.
pub fn format_diag_summary(t: &QtSessionTelemetry) -> String {
    format!(
        "ping={} cwpa={} afmt={} cvrp={} rx_bytes={} rx_pkts={} resync_skip={} \
         tx_pkts={} tx_bytes={} tx_fail={} last_rx={} last_sync={} last_asyn={} \
         feed={} feed_parse_fail={} video_out={} audio_out={} codec={}(0x{:08X}) dims={}x{} sps={}",
        u32::from(t.ping_completed != 0),
        u32::from(t.cwpa_completed != 0),
        u32::from(t.afmt_completed != 0),
        u32::from(t.cvrp_completed != 0),
        t.total_rx_bytes,
        t.rx_packets_count,
        t.resync_bytes_skipped,
        t.tx_packets_count,
        t.tx_bytes_count,
        t.tx_fail_count,
        fourcc_to_ascii(t.last_rx_magic),
        fourcc_to_ascii(t.last_sync_subtype),
        fourcc_to_ascii(t.last_asyn_subtype),
        t.feed_packets_count,
        t.feed_parse_fail_count,
        t.video_packets_count,
        t.audio_packets_count,
        fourcc_to_ascii(t.negotiated_codec),
        t.negotiated_codec,
        t.diag_width,
        t.diag_height,
        t.diag_sps_count,
    )
}

#[derive(Clone, Copy, Debug)]
pub struct QtSessionConfig {
    pub valeria_clean_status_bar: bool,
    pub max_width: u32,
    pub max_height: u32,
}

impl Default for QtSessionConfig {
    fn default() -> Self {
        Self {
            valeria_clean_status_bar: true,
            max_width: 1920,
            max_height: 1200,
        }
    }
}

pub struct QtVideoPacketRef<'a> {
    pub annexb_data: &'a [u8],
    pub width: u32,
    pub height: u32,
    pub pts_ns: u64,
    pub is_keyframe: bool,
    pub video_packets_total: u64,
}

pub struct QtAudioPacketRef<'a> {
    pub pcm_s16le: &'a [u8],
    pub sample_rate: u32,
    pub channels: u32,
    pub pts_ns: u64,
    pub audio_packets_total: u64,
}

pub trait QtSessionCallbacks {
    /// Returns `Some(true/false)` when a USB sender is attached, or `None` if no sender is installed.
    fn send_packet(&mut self, pkt: &[u8]) -> Option<bool>;
    fn on_video(&mut self, pkt: QtVideoPacketRef<'_>);
    fn on_audio(&mut self, pkt: QtAudioPacketRef<'_>);
    fn on_stage_log(&mut self, stage: u8, state: u8, msg: &str);
}

struct QtSessionState {
    config: QtSessionConfig,
    clock_origin: Instant,

    next_local_clock_id: u64,
    device_audio_clock_ref: u64,
    local_audio_clock_ref: u64,
    device_video_clock_ref: u64,
    local_video_clock_ref: u64,

    logged_first_feed: bool,
    force_next_sps_pps: bool,

    current_avc_config: AvcDecoderConfig,
    current_width: u32,
    current_height: u32,

    telemetry: QtSessionTelemetry,
    annexb_scratch: Vec<u8>,
}

impl QtSessionState {
    fn new(config: QtSessionConfig) -> Self {
        Self {
            config,
            clock_origin: Instant::now(),
            next_local_clock_id: INITIAL_LOCAL_CLOCK_ID,
            device_audio_clock_ref: 0,
            local_audio_clock_ref: 0,
            device_video_clock_ref: 0,
            local_video_clock_ref: 0,
            logged_first_feed: false,
            force_next_sps_pps: true,
            current_avc_config: AvcDecoderConfig::default(),
            current_width: 1920,
            current_height: 1080,
            telemetry: QtSessionTelemetry::default(),
            annexb_scratch: Vec::with_capacity(64 * 1024),
        }
    }

    fn reset(&mut self) {
        self.clock_origin = Instant::now();
        self.next_local_clock_id = INITIAL_LOCAL_CLOCK_ID;
        self.device_audio_clock_ref = 0;
        self.local_audio_clock_ref = 0;
        self.device_video_clock_ref = 0;
        self.local_video_clock_ref = 0;
        self.logged_first_feed = false;
        self.force_next_sps_pps = true;
        self.current_avc_config = AvcDecoderConfig::default();
        self.current_width = 1920;
        self.current_height = 1080;
        self.telemetry = QtSessionTelemetry::default();
        self.annexb_scratch.clear();
    }

    fn current_monotonic_cmtime(&self) -> CmTime {
        let elapsed_ns = self.clock_origin.elapsed().as_nanos();
        let ns = u64::try_from(elapsed_ns).unwrap_or(u64::MAX);
        CmTime {
            value: ns,
            timescale: 1_000_000_000,
            flags: 1,
            epoch: 0,
        }
    }

    fn send_packet<C: QtSessionCallbacks>(&mut self, cb: &mut C, pkt: &[u8]) -> bool {
        match cb.send_packet(pkt) {
            None => true,
            Some(true) => {
                self.telemetry.tx_packets_count = self.telemetry.tx_packets_count.saturating_add(1);
                self.telemetry.tx_bytes_count = self
                    .telemetry
                    .tx_bytes_count
                    .saturating_add(pkt.len() as u64);
                true
            }
            Some(false) => {
                self.telemetry.tx_fail_count = self.telemetry.tx_fail_count.saturating_add(1);
                false
            }
        }
    }

    fn handle_complete_packet<C: QtSessionCallbacks>(&mut self, pkt: &[u8], cb: &mut C) -> bool {
        let top_magic = read_u32_le(pkt, 4).unwrap_or(0);
        self.telemetry.rx_packets_count = self.telemetry.rx_packets_count.saturating_add(1);
        self.telemetry.last_rx_magic = top_magic;

        if top_magic == magic::PING {
            let first_ping = self.telemetry.ping_completed == 0;
            self.telemetry.ping_completed = 1;
            let ping_reply = build_ping_packet();
            let ok = self.send_packet(cb, &ping_reply);
            if first_ping {
                cb.on_stage_log(
                    9,
                    if ok {
                        STAGE_STATE_PASSED
                    } else {
                        STAGE_STATE_FAILED
                    },
                    if ok {
                        "[QT] Handshake 1/4: PING received -> sent PING reply."
                    } else {
                        "[QT] Error: Failed sending PING reply on Bulk OUT."
                    },
                );
            }
            return ok;
        }
        if top_magic == magic::SYNC {
            return self.handle_sync_packet(pkt, cb);
        }
        if top_magic == magic::ASYN {
            return self.handle_asyn_packet(pkt, cb);
        }
        true
    }

    fn handle_sync_packet<C: QtSessionCallbacks>(&mut self, pkt: &[u8], cb: &mut C) -> bool {
        if pkt.len() < 28 {
            return true;
        }
        let subtype = read_u32_le(pkt, 16).unwrap_or(0);
        let correlation_id = read_u64_le(pkt, 20).unwrap_or(0);
        self.telemetry.last_sync_subtype = subtype;

        match subtype {
            magic::CWPA => {
                if pkt.len() < 36 {
                    return true;
                }
                let first_cwpa = self.telemetry.cwpa_completed == 0;
                self.device_audio_clock_ref = read_u64_le(pkt, 28).unwrap_or(0);
                self.telemetry.device_audio_clock_ref = self.device_audio_clock_ref;
                self.local_audio_clock_ref = self.next_local_clock_id;
                self.next_local_clock_id = self.next_local_clock_id.wrapping_add(1);
                self.telemetry.cwpa_completed = 1;

                let rply = build_rply_clock_ref(correlation_id, self.local_audio_clock_ref);
                if !self.send_packet(cb, &rply) {
                    if first_cwpa {
                        cb.on_stage_log(
                            10,
                            STAGE_STATE_FAILED,
                            "[QT] Error: Failed sending CWPA clock RPLY on Bulk OUT.",
                        );
                    }
                    return false;
                }

                let hpd1_dict = build_hpd1_device_info_dict(
                    self.config.valeria_clean_status_bar,
                    self.config.max_width,
                    self.config.max_height,
                );
                let hpd1_pkt = build_asyn_dict_packet(magic::HPD1, magic::EMPTY_CF_TYPE, &hpd1_dict);
                if !self.send_packet(cb, &hpd1_pkt) {
                    if first_cwpa {
                        cb.on_stage_log(
                            10,
                            STAGE_STATE_FAILED,
                            "[QT] Error: Failed sending HPD1 capabilities on Bulk OUT.",
                        );
                    }
                    return false;
                }

                let hpa1_dict = build_hpa1_device_info_dict();
                let hpa1_pkt =
                    build_asyn_dict_packet(magic::HPA1, self.device_audio_clock_ref, &hpa1_dict);
                let ok = self.send_packet(cb, &hpa1_pkt);
                if first_cwpa {
                    cb.on_stage_log(
                        10,
                        if ok {
                            STAGE_STATE_PASSED
                        } else {
                            STAGE_STATE_FAILED
                        },
                        if ok {
                            "[QT] Handshake 2/4: SYNC CWPA received -> sent HPD1/HPA1 capabilities."
                        } else {
                            "[QT] Error: Failed sending HPD1/HPA1 on Bulk OUT."
                        },
                    );
                }
                ok
            }

            magic::AFMT => {
                if pkt.len() >= 68 {
                    if let Some(asbd) = parse_audio_stream_basic_description(&pkt[28..]) {
                        self.telemetry.audio_format = asbd;
                    }
                }
                let rply = build_rply_afmt_ok(correlation_id);
                let ok = self.send_packet(cb, &rply);
                self.telemetry.afmt_completed = u8::from(ok);
                let rate = if self.telemetry.audio_format.sample_rate > 0.0 {
                    self.telemetry.audio_format.sample_rate
                } else {
                    48000.0
                };
                let ch = if self.telemetry.audio_format.channels_per_frame > 0 {
                    self.telemetry.audio_format.channels_per_frame
                } else {
                    2
                };
                let msg = format!(
                    "[QT] Handshake 3/4: SYNC AFMT negotiated ({rate:.0} Hz, {ch} ch)."
                );
                cb.on_stage_log(
                    11,
                    if ok {
                        STAGE_STATE_WAITING
                    } else {
                        STAGE_STATE_FAILED
                    },
                    &msg,
                );
                ok
            }

            magic::CVRP => {
                if pkt.len() < 36 {
                    return true;
                }
                let first_cvrp = self.telemetry.cvrp_completed == 0;
                self.device_video_clock_ref = read_u64_le(pkt, 28).unwrap_or(0);
                self.local_video_clock_ref = self.next_local_clock_id;
                self.next_local_clock_id = self.next_local_clock_id.wrapping_add(1);

                if pkt.len() > 36 {
                    if let Some(dict) = parse_string_dict(&pkt[36..]) {
                        for entry in dict.entries {
                            if let DictValue::FormatDesc(fd) = entry.value {
                                if fd.codec != 0 {
                                    self.telemetry.negotiated_codec = fd.codec;
                                }
                                if !fd.avc_config.sps_list.is_empty() {
                                    self.current_avc_config = fd.avc_config;
                                    self.force_next_sps_pps = true;
                                }
                                if fd.width > 0 && fd.height > 0 {
                                    self.current_width = fd.width;
                                    self.current_height = fd.height;
                                }
                            }
                        }
                    }
                }

                self.telemetry.cvrp_completed = 1;
                self.telemetry.diag_width = self.current_width;
                self.telemetry.diag_height = self.current_height;
                self.telemetry.diag_sps_count = self.current_avc_config.sps_list.len() as u32;

                let rply = build_rply_clock_ref(correlation_id, self.local_video_clock_ref);
                if !self.send_packet(cb, &rply) {
                    if first_cvrp {
                        cb.on_stage_log(
                            11,
                            STAGE_STATE_FAILED,
                            "[QT] Error: Failed sending CVRP clock RPLY on Bulk OUT.",
                        );
                    }
                    return false;
                }
                let need = build_asyn_need_packet(self.device_video_clock_ref);
                let ok = self.send_packet(cb, &need);
                if first_cvrp {
                    cb.on_stage_log(
                        11,
                        if ok {
                            STAGE_STATE_PASSED
                        } else {
                            STAGE_STATE_FAILED
                        },
                        if ok {
                            "[QT] Handshake 4/4: SYNC CVRP received -> video clock ready, sent NEED."
                        } else {
                            "[QT] Error: Failed sending initial NEED packet."
                        },
                    );
                }
                ok
            }

            magic::CLOK => {
                let new_clock = self.next_local_clock_id;
                self.next_local_clock_id = self.next_local_clock_id.wrapping_add(1);
                let rply = build_rply_clock_ref(correlation_id, new_clock);
                self.send_packet(cb, &rply)
            }

            magic::TIME => {
                let now = self.current_monotonic_cmtime();
                let rply = build_rply_cmtime(correlation_id, &now);
                self.send_packet(cb, &rply)
            }

            magic::SKEW => {
                let nominal_rate = if self.telemetry.audio_format.sample_rate > 0.0 {
                    self.telemetry.audio_format.sample_rate
                } else {
                    48000.0
                };
                let rply = build_rply_skew(correlation_id, nominal_rate);
                self.send_packet(cb, &rply)
            }

            magic::OG | magic::STOP => {
                let rply = build_rply_zero64(correlation_id);
                self.send_packet(cb, &rply)
            }

            _ => {
                let rply = build_rply_zero64(correlation_id);
                self.send_packet(cb, &rply)
            }
        }
    }

    fn handle_asyn_packet<C: QtSessionCallbacks>(&mut self, pkt: &[u8], cb: &mut C) -> bool {
        if pkt.len() < 20 {
            return true;
        }
        let subtype = read_u32_le(pkt, 16).unwrap_or(0);
        self.telemetry.last_asyn_subtype = subtype;

        if subtype == magic::FEED {
            if pkt.len() <= 20 {
                return true;
            }
            self.telemetry.feed_packets_count = self.telemetry.feed_packets_count.saturating_add(1);
            let sbuf_slice = &pkt[20..];
            if let Some(sbuf) = parse_sample_buffer_view(sbuf_slice) {
                let mut fd_codec: u32 = 0;
                if let Some(fd) = sbuf.format_description {
                    fd_codec = fd.codec;
                    if fd_codec != 0 {
                        self.telemetry.negotiated_codec = fd_codec;
                    }
                    if !fd.avc_config.sps_list.is_empty() {
                        self.current_avc_config = fd.avc_config;
                        self.force_next_sps_pps = true;
                    }
                    if fd.width > 0 && fd.height > 0 {
                        self.current_width = fd.width;
                        self.current_height = fd.height;
                    }
                }
                self.telemetry.diag_width = self.current_width;
                self.telemetry.diag_height = self.current_height;
                self.telemetry.diag_sps_count = self.current_avc_config.sps_list.len() as u32;

                let sample_data = &sbuf_slice
                    [sbuf.sample_data_offset..sbuf.sample_data_offset + sbuf.sample_data_len];

                if !self.logged_first_feed {
                    self.logged_first_feed = true;
                    let eff_codec = if fd_codec != 0 {
                        fd_codec
                    } else {
                        self.telemetry.negotiated_codec
                    };
                    let is_hevc = eff_codec == 0x6876_6331 || eff_codec == 0x6865_7631;
                    let msg = if is_hevc {
                        format!(
                            "[QT] First FEED video sample arrived with unsupported HEVC codec ({}/0x{:08X}, {} bytes, {}x{}) instead of H.264!",
                            fourcc_to_ascii(eff_codec),
                            eff_codec,
                            sample_data.len(),
                            self.current_width,
                            self.current_height,
                        )
                    } else {
                        format!(
                            "[QT] First FEED video sample arrived ({} bytes, {}x{}, sps={}, pps={}, nal_len={}, codec={}/0x{:08X}).",
                            sample_data.len(),
                            self.current_width,
                            self.current_height,
                            self.current_avc_config.sps_list.len(),
                            self.current_avc_config.pps_list.len(),
                            self.current_avc_config.nal_length_size,
                            fourcc_to_ascii(eff_codec),
                            eff_codec,
                        )
                    };
                    cb.on_stage_log(
                        12,
                        if is_hevc {
                            STAGE_STATE_FAILED
                        } else {
                            STAGE_STATE_WAITING
                        },
                        &msg,
                    );
                }

                // Strict 1 FEED <-> 1 NEED flow control: send NEED immediately before decode
                let mut need_ok = true;
                if self.device_video_clock_ref != 0 {
                    let need = build_asyn_need_packet(self.device_video_clock_ref);
                    need_ok = self.send_packet(cb, &need);
                }

                if need_ok && !sample_data.is_empty() {
                    let nal_len_size = if self.current_avc_config.nal_length_size > 0 {
                        self.current_avc_config.nal_length_size
                    } else {
                        4
                    };
                    let has_param_sets = !self.current_avc_config.sps_list.is_empty();
                    let only_on_idr = !self.force_next_sps_pps;
                    let is_idr = convert_avcc_config_to_annexb_into(
                        sample_data,
                        nal_len_size,
                        if has_param_sets {
                            Some(&self.current_avc_config)
                        } else {
                            None
                        },
                        only_on_idr,
                        &mut self.annexb_scratch,
                    );
                    if has_param_sets && (is_idr || self.force_next_sps_pps) {
                        self.force_next_sps_pps = false;
                    }
                    if !self.annexb_scratch.is_empty() {
                        self.telemetry.video_packets_count =
                            self.telemetry.video_packets_count.saturating_add(1);
                        let pts_ns = (sbuf.pts.seconds() * 1e9) as u64;
                        cb.on_video(QtVideoPacketRef {
                            annexb_data: &self.annexb_scratch,
                            width: self.current_width,
                            height: self.current_height,
                            pts_ns,
                            is_keyframe: is_idr,
                            video_packets_total: self.telemetry.video_packets_count,
                        });
                    }
                }
                return need_ok;
            }

            self.telemetry.feed_parse_fail_count =
                self.telemetry.feed_parse_fail_count.saturating_add(1);
            if self.device_video_clock_ref != 0 {
                let need = build_asyn_need_packet(self.device_video_clock_ref);
                return self.send_packet(cb, &need);
            }
            return true;
        }

        if subtype == magic::EAT {
            if pkt.len() <= 20 {
                return true;
            }
            let sbuf_slice = &pkt[20..];
            if let Some(sbuf) = parse_sample_buffer_view(sbuf_slice) {
                let sample_data = &sbuf_slice
                    [sbuf.sample_data_offset..sbuf.sample_data_offset + sbuf.sample_data_len];
                if !sample_data.is_empty() {
                    let sample_rate = if self.telemetry.audio_format.sample_rate > 0.0 {
                        self.telemetry.audio_format.sample_rate as u32
                    } else {
                        48000
                    };
                    let channels = if self.telemetry.audio_format.channels_per_frame > 0 {
                        self.telemetry.audio_format.channels_per_frame
                    } else {
                        2
                    };
                    let pts_ns = (sbuf.pts.seconds() * 1e9) as u64;
                    self.telemetry.audio_packets_count =
                        self.telemetry.audio_packets_count.saturating_add(1);
                    cb.on_audio(QtAudioPacketRef {
                        pcm_s16le: sample_data,
                        sample_rate,
                        channels,
                        pts_ns,
                        audio_packets_total: self.telemetry.audio_packets_count,
                    });
                }
            }
            return true;
        }

        // SPRP, SRAT, TBAS, TJMP, RELS require no response
        true
    }
}

pub struct QtSession {
    rx_buffer: Vec<u8>,
    rx_read_offset: usize,
    state: QtSessionState,
}

impl QtSession {
    pub fn new(config: QtSessionConfig) -> Self {
        Self {
            rx_buffer: Vec::with_capacity(256 * 1024),
            rx_read_offset: 0,
            state: QtSessionState::new(config),
        }
    }

    pub fn reset(&mut self) {
        self.rx_buffer.clear();
        self.rx_read_offset = 0;
        self.state.reset();
    }

    pub fn telemetry(&self) -> QtSessionTelemetry {
        self.state.telemetry
    }

    pub fn build_stop_packets(&self) -> Vec<[u8; 20]> {
        let mut pkts = Vec::with_capacity(2);
        if self.state.device_audio_clock_ref != 0 {
            pkts.push(build_asyn_hpa0_packet(self.state.device_audio_clock_ref));
        }
        pkts.push(build_asyn_hpd0_packet());
        pkts
    }

    pub fn feed_usb_bytes<C: QtSessionCallbacks>(&mut self, chunk: &[u8], cb: &mut C) -> bool {
        if chunk.is_empty() {
            return true;
        }
        self.state.telemetry.total_rx_bytes = self
            .state
            .telemetry
            .total_rx_bytes
            .saturating_add(chunk.len() as u64);

        if self.rx_read_offset > 0 {
            if self.rx_read_offset >= self.rx_buffer.len() {
                self.rx_buffer.clear();
                self.rx_read_offset = 0;
            } else if self.rx_read_offset >= 65536
                || self.rx_read_offset.saturating_mul(2) >= self.rx_buffer.len()
            {
                self.rx_buffer.drain(..self.rx_read_offset);
                self.rx_read_offset = 0;
            }
        }

        self.rx_buffer.extend_from_slice(chunk);

        let mut cursor = self.rx_read_offset;
        let total_len = self.rx_buffer.len();
        while total_len.saturating_sub(cursor) >= 8 {
            let view = &self.rx_buffer[cursor..total_len];
            let pkt_len = read_u32_le(view, 0).unwrap_or(0) as usize;
            let pkt_magic = read_u32_le(view, 4).unwrap_or(0);

            let known_magic = matches!(
                pkt_magic,
                magic::PING | magic::SYNC | magic::ASYN | magic::RPLY
            );
            if !known_magic || !(16..=MAX_PACKET_SIZE).contains(&pkt_len) {
                cursor += 1;
                self.state.telemetry.resync_bytes_skipped = self
                    .state
                    .telemetry
                    .resync_bytes_skipped
                    .saturating_add(1);
                continue;
            }

            if view.len() < pkt_len {
                break;
            }

            let pkt = &self.rx_buffer[cursor..cursor + pkt_len];
            if !self.state.handle_complete_packet(pkt, cb) {
                self.rx_read_offset = cursor + pkt_len;
                if self.rx_read_offset >= self.rx_buffer.len() {
                    self.rx_buffer.clear();
                    self.rx_read_offset = 0;
                }
                return false;
            }
            cursor += pkt_len;
        }

        if cursor >= self.rx_buffer.len() {
            self.rx_buffer.clear();
            self.rx_read_offset = 0;
        } else {
            self.rx_read_offset = cursor;
        }
        true
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::coremedia::{write_u32_le, write_u64_le};

    struct TestCb {
        tx: Vec<Vec<u8>>,
        videos: Vec<(Vec<u8>, bool)>,
        audios: Vec<Vec<u8>>,
        logs: Vec<(u8, u8, String)>,
    }

    impl QtSessionCallbacks for TestCb {
        fn send_packet(&mut self, pkt: &[u8]) -> Option<bool> {
            self.tx.push(pkt.to_vec());
            Some(true)
        }
        fn on_video(&mut self, pkt: QtVideoPacketRef<'_>) {
            self.videos.push((pkt.annexb_data.to_vec(), pkt.is_keyframe));
        }
        fn on_audio(&mut self, pkt: QtAudioPacketRef<'_>) {
            self.audios.push(pkt.pcm_s16le.to_vec());
        }
        fn on_stage_log(&mut self, stage: u8, state: u8, msg: &str) {
            self.logs.push((stage, state, msg.to_string()));
        }
    }

    #[test]
    fn resync_and_handshake_state_machine() {
        let mut session = QtSession::new(QtSessionConfig::default());
        let mut cb = TestCb {
            tx: Vec::new(),
            videos: Vec::new(),
            audios: Vec::new(),
            logs: Vec::new(),
        };

        let mut wire = vec![0xDE, 0xAD, 0xBE]; // 3 garbage bytes to test resync
        wire.extend_from_slice(&build_ping_packet());

        // CWPA
        let mut cwpa = Vec::new();
        write_u32_le(&mut cwpa, 36);
        write_u32_le(&mut cwpa, magic::SYNC);
        write_u64_le(&mut cwpa, magic::EMPTY_CF_TYPE);
        write_u32_le(&mut cwpa, magic::CWPA);
        write_u64_le(&mut cwpa, 0x1111_2222);
        write_u64_le(&mut cwpa, 0xAAAA_BBBB);
        wire.extend_from_slice(&cwpa);

        // CVRP
        let mut cvrp = Vec::new();
        write_u32_le(&mut cvrp, 36);
        write_u32_le(&mut cvrp, magic::SYNC);
        write_u64_le(&mut cvrp, magic::EMPTY_CF_TYPE);
        write_u32_le(&mut cvrp, magic::CVRP);
        write_u64_le(&mut cvrp, 0x3333_4444);
        write_u64_le(&mut cvrp, 0xCCCC_DDDD);
        wire.extend_from_slice(&cvrp);

        for chunk in wire.chunks(5) {
            assert!(session.feed_usb_bytes(chunk, &mut cb));
        }

        let t = session.telemetry();
        assert_eq!(t.resync_bytes_skipped, 3);
        assert_eq!(t.ping_completed, 1);
        assert_eq!(t.cwpa_completed, 1);
        assert_eq!(t.cvrp_completed, 1);
        assert_eq!(cb.tx.len(), 6); // PING + CWPA_RPLY + HPD1 + HPA1 + CVRP_RPLY + NEED
        assert_eq!(session.build_stop_packets().len(), 2); // HPA0 + HPD0

        let diag = format_diag_summary(&t);
        assert!(diag.contains("ping=1 cwpa=1"));
        assert!(diag.contains("resync_skip=3"));
    }
}
