//! Memory-safe incremental parsers & wire builders for TJCap's Android streaming protocols:
//! - scrcpy v5.0.1 Video & Audio TCP byte streams (ADB zero-APK mode)
//! - TJCap Companion APK USB AOA v2 multiplexed bulk stream ('JCAO')

pub const SCRCPY_DEVICE_NAME_FIELD_LEN: usize = 64;
pub const SCRCPY_CODEC_ID_H264: u32 = 0x6832_3634; // 'h264'
pub const SCRCPY_CODEC_ID_RAW: u32 = 0x0072_6177; // '\0raw'
pub const SCRCPY_STREAM_DISABLED_CODE: u32 = 0x0000_0000;
pub const SCRCPY_STREAM_ERROR_CODE: u32 = 0x0000_0001;

pub const SCRCPY_PACKET_FLAG_SESSION: u64 = 1u64 << 63;
pub const SCRCPY_PACKET_FLAG_CONFIG: u64 = 1u64 << 62;
pub const SCRCPY_PACKET_FLAG_KEYFRAME: u64 = 1u64 << 61;
pub const SCRCPY_PTS_MASK: u64 = (1u64 << 61) - 1;

pub const SCRCPY_MAX_PACKET_BYTES: usize = 16 * 1024 * 1024; // 16 MB sanity guard

pub const TJCAP_AOA_MAGIC: u32 = 0x4A43_414F; // 'JCAO'
pub const TJCAP_AOA_VERSION: u8 = 1;
pub const TJCAP_AOA_CTRL_FRAME_BYTES: usize = 24;
pub const TJCAP_AOA_STREAM_HEADER_BYTES: usize = 20;

pub const AOA_CTRL_FLAG_ENABLE_AUDIO: u8 = 1 << 0;
pub const AOA_CTRL_FLAG_LOCK_ORIENTATION: u8 = 1 << 1;

pub const AOA_PKT_HELLO_DEVICE_META: u8 = 0x10;
pub const AOA_PKT_VIDEO_CONFIG_SPS_PPS: u8 = 0x20;
pub const AOA_PKT_VIDEO_H264_KEYFRAME: u8 = 0x21;
pub const AOA_PKT_VIDEO_H264_FRAME: u8 = 0x22;
pub const AOA_PKT_VIDEO_SIZE_CHANGED: u8 = 0x23;
pub const AOA_PKT_AUDIO_PCM_S16LE: u8 = 0x30;
pub const AOA_PKT_AUDIO_UNSUPPORTED: u8 = 0x31;
pub const AOA_PKT_HEARTBEAT: u8 = 0x40;

#[inline]
fn read_be32(slice: &[u8]) -> u32 {
    u32::from_be_bytes([slice[0], slice[1], slice[2], slice[3]])
}

#[inline]
fn read_be64(slice: &[u8]) -> u64 {
    u64::from_be_bytes([
        slice[0], slice[1], slice[2], slice[3], slice[4], slice[5], slice[6], slice[7],
    ])
}

/// Scans an Annex-B H.264 byte slice for an SPS NAL unit (type 7) preceded by a 3- or 4-byte start code.
pub fn contains_h264_sps_nalu(data: &[u8]) -> bool {
    let len = data.len();
    if len < 4 {
        return false;
    }
    let mut i = 0usize;
    while i + 4 < len {
        // Jump straight to the next 0x00 byte inside [i .. len - 4].
        let search_slice = &data[i..len - 4];
        let Some(rel) = search_slice.iter().position(|&b| b == 0x00) else {
            return false;
        };
        i += rel;
        if data[i + 1] == 0x00 {
            let nal_idx = if data[i + 2] == 0x01 {
                Some(i + 3)
            } else if data[i + 2] == 0x00 && i + 4 < len && data[i + 3] == 0x01 {
                Some(i + 4)
            } else {
                None
            };
            if let Some(idx) = nal_idx {
                if idx < len && (data[idx] & 0x1F) == 7 {
                    return true;
                }
            }
        }
        i += 1;
    }
    false
}

fn compact_read_buffer(buf: &mut Vec<u8>, read_pos: &mut usize) {
    if *read_pos == 0 {
        return;
    }
    if *read_pos >= buf.len() {
        buf.clear();
        *read_pos = 0;
    } else if *read_pos >= 65_536 || *read_pos * 2 >= buf.len() {
        buf.copy_within(*read_pos.., 0);
        let rem = buf.len() - *read_pos;
        buf.truncate(rem);
        *read_pos = 0;
    }
}

fn parse_c_string_prefix(field: &[u8]) -> String {
    let end = field.iter().position(|&b| b == 0).unwrap_or(field.len());
    String::from_utf8_lossy(&field[..end]).into_owned()
}

/// Borrowed view of an emitted H.264 Annex-B video frame (valid for the duration of the callback).
pub struct VideoPacketView<'a> {
    pub annexb_data: &'a [u8],
    pub pts_ns: u64,
    pub width: u32,
    pub height: u32,
    pub is_config: bool,
    pub is_keyframe: bool,
}

/// Borrowed view of an emitted 48 kHz stereo s16le PCM audio chunk.
pub struct AudioPacketView<'a> {
    pub pcm_s16le: &'a [u8],
    pub pts_ns: u64,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum VideoState {
    WaitDummyByte,
    WaitDeviceMeta,
    WaitCodecHeader,
    WaitRecordHeader,
    WaitPacketPayload,
    Failed,
}

pub struct ScrcpyVideoParser {
    state: VideoState,
    buf: Vec<u8>,
    read_pos: usize,
    device_name: String,
    codec_id: u32,
    session_width: u32,
    session_height: u32,
    pending_pts_flags: u64,
    pending_payload_size: usize,
    latest_csd_annexb: Vec<u8>,
    csd_prepended_since_update: bool,
    frames_parsed: u64,
    scratch_frame: Vec<u8>,
}

impl ScrcpyVideoParser {
    pub fn new(expect_dummy_byte: bool) -> Self {
        let mut p = Self {
            state: VideoState::WaitDummyByte,
            buf: Vec::new(),
            read_pos: 0,
            device_name: String::new(),
            codec_id: 0,
            session_width: 0,
            session_height: 0,
            pending_pts_flags: 0,
            pending_payload_size: 0,
            latest_csd_annexb: Vec::new(),
            csd_prepended_since_update: false,
            frames_parsed: 0,
            scratch_frame: Vec::new(),
        };
        p.reset(expect_dummy_byte);
        p
    }

    pub fn reset(&mut self, expect_dummy_byte: bool) {
        self.state = if expect_dummy_byte {
            VideoState::WaitDummyByte
        } else {
            VideoState::WaitDeviceMeta
        };
        self.buf.clear();
        self.read_pos = 0;
        self.device_name.clear();
        self.codec_id = 0;
        self.session_width = 0;
        self.session_height = 0;
        self.pending_pts_flags = 0;
        self.pending_payload_size = 0;
        self.latest_csd_annexb.clear();
        self.csd_prepended_since_update = false;
        self.frames_parsed = 0;
        self.scratch_frame.clear();
    }

    pub fn device_name(&self) -> &str {
        &self.device_name
    }

    pub fn codec_id(&self) -> u32 {
        self.codec_id
    }

    pub fn session_width(&self) -> u32 {
        self.session_width
    }

    pub fn session_height(&self) -> u32 {
        self.session_height
    }

    pub fn frames_parsed(&self) -> u64 {
        self.frames_parsed
    }

    pub fn feed_bytes<FM, FV>(
        &mut self,
        chunk: &[u8],
        mut on_device_meta: FM,
        mut on_video_packet: FV,
    ) -> Result<(), String>
    where
        FM: FnMut(&str),
        FV: FnMut(VideoPacketView<'_>),
    {
        if self.state == VideoState::Failed {
            return Err("Video stream parser is in failed state.".to_string());
        }
        if chunk.is_empty() {
            return Ok(());
        }

        self.buf.extend_from_slice(chunk);

        loop {
            let avail = self.buf.len() - self.read_pos;
            match self.state {
                VideoState::WaitDummyByte => {
                    if avail < 1 {
                        break;
                    }
                    self.read_pos += 1;
                    self.state = VideoState::WaitDeviceMeta;
                }
                VideoState::WaitDeviceMeta => {
                    if avail < SCRCPY_DEVICE_NAME_FIELD_LEN {
                        break;
                    }
                    let field = &self.buf[self.read_pos..self.read_pos + SCRCPY_DEVICE_NAME_FIELD_LEN];
                    self.device_name = parse_c_string_prefix(field);
                    self.read_pos += SCRCPY_DEVICE_NAME_FIELD_LEN;
                    on_device_meta(&self.device_name);
                    self.state = VideoState::WaitCodecHeader;
                }
                VideoState::WaitCodecHeader => {
                    if avail < 4 {
                        break;
                    }
                    let codec_id = read_be32(&self.buf[self.read_pos..self.read_pos + 4]);
                    self.codec_id = codec_id;
                    self.read_pos += 4;
                    if codec_id == SCRCPY_STREAM_DISABLED_CODE || codec_id == SCRCPY_STREAM_ERROR_CODE {
                        self.state = VideoState::Failed;
                        return Err(format!(
                            "Android video encoder reported failure on device (codec header={codec_id})."
                        ));
                    }
                    if codec_id != SCRCPY_CODEC_ID_H264 {
                        self.state = VideoState::Failed;
                        return Err(
                            "Unexpected video codec ID from server (expected H.264 0x68323634)."
                                .to_string(),
                        );
                    }
                    self.state = VideoState::WaitRecordHeader;
                }
                VideoState::WaitRecordHeader => {
                    if avail < 12 {
                        break;
                    }
                    let hdr = &self.buf[self.read_pos..self.read_pos + 12];
                    let hdr64 = read_be64(&hdr[0..8]);
                    let word2 = read_be32(&hdr[8..12]);
                    self.read_pos += 12;

                    if (hdr64 & SCRCPY_PACKET_FLAG_SESSION) != 0 {
                        let new_w = (hdr64 & 0xFFFF_FFFF) as u32;
                        let new_h = word2;
                        if new_w > 0 && new_w <= 8192 && new_h > 0 && new_h <= 8192 {
                            self.session_width = new_w;
                            self.session_height = new_h;
                        }
                        continue;
                    }

                    let payload_len = word2 as usize;
                    if payload_len > SCRCPY_MAX_PACKET_BYTES {
                        self.state = VideoState::Failed;
                        return Err(format!("Corrupt video packet length ({word2} bytes)."));
                    }
                    self.pending_pts_flags = hdr64;
                    self.pending_payload_size = payload_len;
                    self.state = VideoState::WaitPacketPayload;
                }
                VideoState::WaitPacketPayload => {
                    if avail < self.pending_payload_size {
                        break;
                    }
                    let is_cfg = (self.pending_pts_flags & SCRCPY_PACKET_FLAG_CONFIG) != 0;
                    let is_key = (self.pending_pts_flags & SCRCPY_PACKET_FLAG_KEYFRAME) != 0;
                    let pts_us = if is_cfg {
                        0
                    } else {
                        self.pending_pts_flags & SCRCPY_PTS_MASK
                    };

                    let start = self.read_pos;
                    let end = start + self.pending_payload_size;
                    self.read_pos = end;
                    self.state = VideoState::WaitRecordHeader;

                    if is_cfg {
                        self.latest_csd_annexb.clear();
                        self.latest_csd_annexb.extend_from_slice(&self.buf[start..end]);
                        self.csd_prepended_since_update = false;
                        continue;
                    }

                    let raw_payload = &self.buf[start..end];
                    let need_prepend = !self.latest_csd_annexb.is_empty()
                        && (is_key || !self.csd_prepended_since_update)
                        && !contains_h264_sps_nalu(raw_payload);

                    self.frames_parsed += 1;
                    let pts_ns = pts_us.saturating_mul(1000);
                    let width = self.session_width;
                    let height = self.session_height;

                    if need_prepend {
                        self.scratch_frame.clear();
                        self.scratch_frame
                            .reserve(self.latest_csd_annexb.len() + raw_payload.len());
                        self.scratch_frame.extend_from_slice(&self.latest_csd_annexb);
                        self.scratch_frame.extend_from_slice(raw_payload);
                        self.csd_prepended_since_update = true;
                        on_video_packet(VideoPacketView {
                            annexb_data: &self.scratch_frame,
                            pts_ns,
                            width,
                            height,
                            is_config: false,
                            is_keyframe: is_key,
                        });
                    } else {
                        on_video_packet(VideoPacketView {
                            annexb_data: raw_payload,
                            pts_ns,
                            width,
                            height,
                            is_config: false,
                            is_keyframe: is_key,
                        });
                    }
                }
                VideoState::Failed => break,
            }
        }

        compact_read_buffer(&mut self.buf, &mut self.read_pos);
        Ok(())
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum AudioState {
    WaitCodecHeader,
    WaitRecordHeader,
    WaitPacketPayload,
    Disabled,
    Failed,
}

pub struct ScrcpyAudioParser {
    state: AudioState,
    buf: Vec<u8>,
    read_pos: usize,
    codec_id: u32,
    pending_pts_flags: u64,
    pending_payload_size: usize,
    packets_parsed: u64,
}

impl Default for ScrcpyAudioParser {
    fn default() -> Self {
        Self::new()
    }
}

impl ScrcpyAudioParser {
    pub fn new() -> Self {
        Self {
            state: AudioState::WaitCodecHeader,
            buf: Vec::new(),
            read_pos: 0,
            codec_id: 0,
            pending_pts_flags: 0,
            pending_payload_size: 0,
            packets_parsed: 0,
        }
    }

    pub fn reset(&mut self) {
        self.state = AudioState::WaitCodecHeader;
        self.buf.clear();
        self.read_pos = 0;
        self.codec_id = 0;
        self.pending_pts_flags = 0;
        self.pending_payload_size = 0;
        self.packets_parsed = 0;
    }

    pub fn is_disabled_by_device(&self) -> bool {
        self.state == AudioState::Disabled
    }

    pub fn codec_id(&self) -> u32 {
        self.codec_id
    }

    pub fn packets_parsed(&self) -> u64 {
        self.packets_parsed
    }

    pub fn feed_bytes<FD, FA>(
        &mut self,
        chunk: &[u8],
        mut on_disabled: FD,
        mut on_audio_packet: FA,
    ) -> Result<(), String>
    where
        FD: FnMut(bool),
        FA: FnMut(AudioPacketView<'_>),
    {
        if self.state == AudioState::Disabled {
            return Ok(());
        }
        if self.state == AudioState::Failed {
            return Err("Audio stream parser is in failed state.".to_string());
        }
        if chunk.is_empty() {
            return Ok(());
        }

        self.buf.extend_from_slice(chunk);

        loop {
            let avail = self.buf.len() - self.read_pos;
            match self.state {
                AudioState::WaitCodecHeader => {
                    if avail < 4 {
                        break;
                    }
                    let codec_id = read_be32(&self.buf[self.read_pos..self.read_pos + 4]);
                    self.codec_id = codec_id;
                    self.read_pos += 4;

                    if codec_id == SCRCPY_STREAM_DISABLED_CODE || codec_id == SCRCPY_STREAM_ERROR_CODE {
                        self.state = AudioState::Disabled;
                        self.buf.clear();
                        self.read_pos = 0;
                        on_disabled(codec_id == SCRCPY_STREAM_ERROR_CODE);
                        return Ok(());
                    }
                    if codec_id != SCRCPY_CODEC_ID_RAW {
                        self.state = AudioState::Failed;
                        return Err(
                            "Unexpected audio codec ID (expected RAW PCM 0x00726177).".to_string()
                        );
                    }
                    self.state = AudioState::WaitRecordHeader;
                }
                AudioState::WaitRecordHeader => {
                    if avail < 12 {
                        break;
                    }
                    let hdr = &self.buf[self.read_pos..self.read_pos + 12];
                    let hdr64 = read_be64(&hdr[0..8]);
                    let word2 = read_be32(&hdr[8..12]);
                    self.read_pos += 12;

                    if (hdr64 & SCRCPY_PACKET_FLAG_SESSION) != 0 {
                        continue;
                    }
                    let payload_len = word2 as usize;
                    if payload_len > SCRCPY_MAX_PACKET_BYTES {
                        self.state = AudioState::Failed;
                        return Err(format!("Corrupt audio packet length ({word2} bytes)."));
                    }
                    self.pending_pts_flags = hdr64;
                    self.pending_payload_size = payload_len;
                    self.state = AudioState::WaitPacketPayload;
                }
                AudioState::WaitPacketPayload => {
                    if avail < self.pending_payload_size {
                        break;
                    }
                    let is_cfg = (self.pending_pts_flags & SCRCPY_PACKET_FLAG_CONFIG) != 0;
                    let pts_us = if is_cfg {
                        0
                    } else {
                        self.pending_pts_flags & SCRCPY_PTS_MASK
                    };

                    let start = self.read_pos;
                    let end = start + self.pending_payload_size;
                    self.read_pos = end;
                    self.state = AudioState::WaitRecordHeader;

                    if !is_cfg && end > start {
                        let aligned = (end - start) & !3usize;
                        if aligned > 0 {
                            self.packets_parsed += 1;
                            on_audio_packet(AudioPacketView {
                                pcm_s16le: &self.buf[start..start + aligned],
                                pts_ns: pts_us.saturating_mul(1000),
                            });
                        }
                    }
                }
                AudioState::Disabled | AudioState::Failed => break,
            }
        }

        compact_read_buffer(&mut self.buf, &mut self.read_pos);
        Ok(())
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
enum AoaState {
    WaitHeader,
    WaitPayload,
    Failed,
}

pub struct TjCapAoaParser {
    state: AoaState,
    buf: Vec<u8>,
    read_pos: usize,
    pending_type: u8,
    pending_meta: u64,
    pending_len: usize,
    device_model: String,
    android_sdk: i32,
    session_width: u32,
    session_height: u32,
    latest_csd_annexb: Vec<u8>,
    csd_prepended_since_update: bool,
    video_frames: u64,
    audio_packets: u64,
    scratch_frame: Vec<u8>,
}

impl Default for TjCapAoaParser {
    fn default() -> Self {
        Self::new()
    }
}

impl TjCapAoaParser {
    pub fn new() -> Self {
        Self {
            state: AoaState::WaitHeader,
            buf: Vec::new(),
            read_pos: 0,
            pending_type: 0,
            pending_meta: 0,
            pending_len: 0,
            device_model: String::new(),
            android_sdk: 0,
            session_width: 0,
            session_height: 0,
            latest_csd_annexb: Vec::new(),
            csd_prepended_since_update: false,
            video_frames: 0,
            audio_packets: 0,
            scratch_frame: Vec::new(),
        }
    }

    pub fn reset(&mut self) {
        self.state = AoaState::WaitHeader;
        self.buf.clear();
        self.read_pos = 0;
        self.pending_type = 0;
        self.pending_meta = 0;
        self.pending_len = 0;
        self.device_model.clear();
        self.android_sdk = 0;
        self.session_width = 0;
        self.session_height = 0;
        self.latest_csd_annexb.clear();
        self.csd_prepended_since_update = false;
        self.video_frames = 0;
        self.audio_packets = 0;
        self.scratch_frame.clear();
    }

    pub fn device_model(&self) -> &str {
        &self.device_model
    }

    pub fn android_sdk(&self) -> i32 {
        self.android_sdk
    }

    pub fn session_width(&self) -> u32 {
        self.session_width
    }

    pub fn session_height(&self) -> u32 {
        self.session_height
    }

    pub fn video_frames_parsed(&self) -> u64 {
        self.video_frames
    }

    pub fn audio_packets_parsed(&self) -> u64 {
        self.audio_packets
    }

    pub fn feed_usb_bulk_bytes<FH, FV, FA, FD>(
        &mut self,
        chunk: &[u8],
        mut on_hello: FH,
        mut on_video: FV,
        mut on_audio: FA,
        mut on_audio_disabled: FD,
    ) -> Result<(), String>
    where
        FH: FnMut(&str, i32, u32, u32),
        FV: FnMut(VideoPacketView<'_>),
        FA: FnMut(AudioPacketView<'_>),
        FD: FnMut(i32),
    {
        if self.state == AoaState::Failed {
            return Err("AOA stream parser is in failed state.".to_string());
        }
        if chunk.is_empty() {
            return Ok(());
        }

        self.buf.extend_from_slice(chunk);

        loop {
            let avail = self.buf.len() - self.read_pos;
            match self.state {
                AoaState::WaitHeader => {
                    if avail < TJCAP_AOA_STREAM_HEADER_BYTES {
                        break;
                    }
                    let window = &self.buf[self.read_pos..];
                    let magic = read_be32(&window[0..4]);
                    if magic != TJCAP_AOA_MAGIC {
                        // Resynchronize scan up to 4 KB in case of leftover stale USB FIFO bytes.
                        let mut resynced = false;
                        let max_scan = avail.saturating_sub(4).min(4095);
                        for off in 1..=max_scan {
                            if read_be32(&window[off..off + 4]) == TJCAP_AOA_MAGIC {
                                self.read_pos += off;
                                resynced = true;
                                break;
                            }
                        }
                        if resynced {
                            continue;
                        }
                        self.state = AoaState::Failed;
                        return Err("Invalid TJCap AOA packet magic (expected 'JCAO').".to_string());
                    }

                    let pkt_type = window[4];
                    let meta = read_be64(&window[8..16]);
                    let len_u32 = read_be32(&window[16..20]);
                    self.read_pos += TJCAP_AOA_STREAM_HEADER_BYTES;

                    let len = len_u32 as usize;
                    if len > SCRCPY_MAX_PACKET_BYTES {
                        self.state = AoaState::Failed;
                        return Err(format!("AOA packet payload exceeds safety limit ({len_u32})."));
                    }

                    self.pending_type = pkt_type;
                    self.pending_meta = meta;
                    self.pending_len = len;
                    self.state = AoaState::WaitPayload;
                }
                AoaState::WaitPayload => {
                    if avail < self.pending_len {
                        break;
                    }
                    let start = self.read_pos;
                    let end = start + self.pending_len;
                    self.read_pos = end;
                    self.state = AoaState::WaitHeader;

                    match self.pending_type {
                        AOA_PKT_HELLO_DEVICE_META => {
                            let payload = &self.buf[start..end];
                            if payload.len() >= 76 {
                                self.device_model = parse_c_string_prefix(&payload[0..64]);
                                self.android_sdk = read_be32(&payload[64..68]) as i32;
                                let w = read_be32(&payload[68..72]);
                                let h = read_be32(&payload[72..76]);
                                if w > 0 && w <= 8192 && h > 0 && h <= 8192 {
                                    self.session_width = w;
                                    self.session_height = h;
                                }
                                on_hello(
                                    &self.device_model,
                                    self.android_sdk,
                                    self.session_width,
                                    self.session_height,
                                );
                            }
                        }
                        AOA_PKT_VIDEO_SIZE_CHANGED => {
                            let payload = &self.buf[start..end];
                            if payload.len() >= 8 {
                                let w = read_be32(&payload[0..4]);
                                let h = read_be32(&payload[4..8]);
                                if w > 0 && w <= 8192 && h > 0 && h <= 8192 {
                                    self.session_width = w;
                                    self.session_height = h;
                                }
                            }
                        }
                        AOA_PKT_VIDEO_CONFIG_SPS_PPS => {
                            let w = ((self.pending_meta >> 32) & 0xFFFF_FFFF) as u32;
                            let h = (self.pending_meta & 0xFFFF_FFFF) as u32;
                            if w > 0 && w <= 8192 && h > 0 && h <= 8192 {
                                self.session_width = w;
                                self.session_height = h;
                            }
                            self.latest_csd_annexb.clear();
                            self.latest_csd_annexb.extend_from_slice(&self.buf[start..end]);
                            self.csd_prepended_since_update = false;
                        }
                        AOA_PKT_VIDEO_H264_KEYFRAME | AOA_PKT_VIDEO_H264_FRAME => {
                            if start == end {
                                continue;
                            }
                            let payload = &self.buf[start..end];
                            let is_key = self.pending_type == AOA_PKT_VIDEO_H264_KEYFRAME;
                            let need_prepend = !self.latest_csd_annexb.is_empty()
                                && (is_key || !self.csd_prepended_since_update)
                                && !contains_h264_sps_nalu(payload);

                            self.video_frames += 1;
                            let pts_ns = self.pending_meta.saturating_mul(1000);
                            let width = self.session_width;
                            let height = self.session_height;

                            if need_prepend {
                                self.scratch_frame.clear();
                                self.scratch_frame
                                    .reserve(self.latest_csd_annexb.len() + payload.len());
                                self.scratch_frame.extend_from_slice(&self.latest_csd_annexb);
                                self.scratch_frame.extend_from_slice(payload);
                                self.csd_prepended_since_update = true;
                                on_video(VideoPacketView {
                                    annexb_data: &self.scratch_frame,
                                    pts_ns,
                                    width,
                                    height,
                                    is_config: false,
                                    is_keyframe: is_key,
                                });
                            } else {
                                on_video(VideoPacketView {
                                    annexb_data: payload,
                                    pts_ns,
                                    width,
                                    height,
                                    is_config: false,
                                    is_keyframe: is_key,
                                });
                            }
                        }
                        AOA_PKT_AUDIO_PCM_S16LE => {
                            let aligned = (end - start) & !3usize;
                            if aligned > 0 {
                                self.audio_packets += 1;
                                on_audio(AudioPacketView {
                                    pcm_s16le: &self.buf[start..start + aligned],
                                    pts_ns: self.pending_meta.saturating_mul(1000),
                                });
                            }
                        }
                        AOA_PKT_AUDIO_UNSUPPORTED => {
                            on_audio_disabled(self.android_sdk);
                        }
                        AOA_PKT_HEARTBEAT => {}
                        _ => {}
                    }
                }
                AoaState::Failed => break,
            }
        }

        compact_read_buffer(&mut self.buf, &mut self.read_pos);
        Ok(())
    }
}

pub fn build_scrcpy_video_wire_header(
    device_name: &[u8],
    include_dummy_byte: bool,
    codec_id: u32,
) -> Vec<u8> {
    let prefix = usize::from(include_dummy_byte);
    let mut out = Vec::with_capacity(prefix + SCRCPY_DEVICE_NAME_FIELD_LEN + 4);
    if include_dummy_byte {
        out.push(0x00);
    }
    let copy_len = device_name.len().min(SCRCPY_DEVICE_NAME_FIELD_LEN - 1);
    out.extend_from_slice(&device_name[..copy_len]);
    out.resize(prefix + SCRCPY_DEVICE_NAME_FIELD_LEN, 0x00);
    out.extend_from_slice(&codec_id.to_be_bytes());
    out
}

pub fn build_scrcpy_session_meta_record(
    width: u32,
    height: u32,
    is_client_resize: bool,
) -> [u8; 12] {
    let flags: u32 = 0x8000_0000 | u32::from(is_client_resize);
    let mut out = [0u8; 12];
    out[0..4].copy_from_slice(&flags.to_be_bytes());
    out[4..8].copy_from_slice(&width.to_be_bytes());
    out[8..12].copy_from_slice(&height.to_be_bytes());
    out
}

pub fn build_scrcpy_frame_packet(
    payload: &[u8],
    pts_us: u64,
    is_config: bool,
    is_keyframe: bool,
) -> Vec<u8> {
    let mut out = Vec::with_capacity(12 + payload.len());
    let pts_flags = if is_config {
        SCRCPY_PACKET_FLAG_CONFIG
    } else {
        let mut v = pts_us & SCRCPY_PTS_MASK;
        if is_keyframe {
            v |= SCRCPY_PACKET_FLAG_KEYFRAME;
        }
        v
    };
    out.extend_from_slice(&pts_flags.to_be_bytes());
    out.extend_from_slice(&(payload.len() as u32).to_be_bytes());
    out.extend_from_slice(payload);
    out
}

pub fn build_tjcap_aoa_control_frame(
    cmd: u8,
    max_fps: u16,
    max_dim: u32,
    video_bitrate_bps: u32,
    enable_audio: bool,
    lock_orientation: bool,
) -> [u8; TJCAP_AOA_CTRL_FRAME_BYTES] {
    let mut out = [0u8; TJCAP_AOA_CTRL_FRAME_BYTES];
    out[0..4].copy_from_slice(&TJCAP_AOA_MAGIC.to_be_bytes());
    out[4] = TJCAP_AOA_VERSION;
    out[5] = cmd;
    out[6..8].copy_from_slice(&max_fps.to_be_bytes());
    out[8..12].copy_from_slice(&max_dim.to_be_bytes());
    out[12..16].copy_from_slice(&video_bitrate_bps.to_be_bytes());
    let mut flags = 0u8;
    if enable_audio {
        flags |= AOA_CTRL_FLAG_ENABLE_AUDIO;
    }
    if lock_orientation {
        flags |= AOA_CTRL_FLAG_LOCK_ORIENTATION;
    }
    out[16] = flags;
    out
}

pub fn build_tjcap_aoa_stream_packet(
    pkt_type: u8,
    pts_us_or_meta: u64,
    payload: &[u8],
) -> Vec<u8> {
    let mut out = Vec::with_capacity(TJCAP_AOA_STREAM_HEADER_BYTES + payload.len());
    out.extend_from_slice(&TJCAP_AOA_MAGIC.to_be_bytes());
    out.push(pkt_type);
    out.push(0);
    out.extend_from_slice(&0u16.to_be_bytes());
    out.extend_from_slice(&pts_us_or_meta.to_be_bytes());
    out.extend_from_slice(&(payload.len() as u32).to_be_bytes());
    out.extend_from_slice(payload);
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn h264_sps_detection_handles_3byte_4byte_and_short_buffers() {
        assert!(!contains_h264_sps_nalu(&[]));
        assert!(!contains_h264_sps_nalu(&[0, 0, 1]));
        assert!(!contains_h264_sps_nalu(&[0, 0, 0, 1, 0x65, 0x88]));
        assert!(contains_h264_sps_nalu(&[0, 0, 0, 1, 0x67, 0x42, 0x00]));
        assert!(contains_h264_sps_nalu(&[0xFF, 0, 0, 1, 0x27, 0x10]));
        assert!(contains_h264_sps_nalu(&[0, 0, 0, 1, 0x68, 0, 0, 0, 1, 0x67, 0x42]));
    }

    #[test]
    fn scrcpy_video_parser_handles_fragmented_bytes_and_csd_prepend() {
        let mut stream = build_scrcpy_video_wire_header(b"Samsung SM-S9280", true, SCRCPY_CODEC_ID_H264);
        stream.extend_from_slice(&build_scrcpy_session_meta_record(3120, 1440, false));
        let sps_pps = [0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0x00, 0x00, 0x00, 0x01, 0x68, 0xCE];
        stream.extend_from_slice(&build_scrcpy_frame_packet(&sps_pps, 0, true, false));
        let idr = [0x00, 0x00, 0x00, 0x01, 0x65, 0x88, 0x99];
        stream.extend_from_slice(&build_scrcpy_frame_packet(&idr, 16_667, false, true));
        let p_frame = [0x00, 0x00, 0x00, 0x01, 0x41, 0x11];
        stream.extend_from_slice(&build_scrcpy_frame_packet(&p_frame, 33_333, false, false));

        let mut parser = ScrcpyVideoParser::new(true);
        let mut seen_device = String::new();
        let mut frames: Vec<(Vec<u8>, u64, u32, u32, bool)> = Vec::new();

        // Feed 3 bytes at a time to stress state-machine fragmentation boundaries.
        for chunk in stream.chunks(3) {
            parser
                .feed_bytes(
                    chunk,
                    |name| seen_device = name.to_string(),
                    |pkt| {
                        frames.push((
                            pkt.annexb_data.to_vec(),
                            pkt.pts_ns,
                            pkt.width,
                            pkt.height,
                            pkt.is_keyframe,
                        ));
                    },
                )
                .expect("feed_bytes should succeed");
        }

        assert_eq!(seen_device, "Samsung SM-S9280");
        assert_eq!(parser.codec_id(), SCRCPY_CODEC_ID_H264);
        assert_eq!(parser.session_width(), 3120);
        assert_eq!(parser.session_height(), 1440);
        assert_eq!(parser.frames_parsed(), 2);
        assert_eq!(frames.len(), 2);
        // Keyframe must have SPS/PPS prepended.
        assert_eq!(frames[0].0.len(), sps_pps.len() + idr.len());
        assert!(frames[0].0.starts_with(&sps_pps));
        assert_eq!(frames[0].1, 16_667_000);
        assert!(frames[0].4);
        // Following P-frame must NOT re-prepend SPS/PPS.
        assert_eq!(frames[1].0, p_frame);
        assert_eq!(frames[1].1, 33_333_000);
        assert!(!frames[1].4);
    }

    #[test]
    fn scrcpy_video_parser_rejects_oversized_packet() {
        let mut stream = build_scrcpy_video_wire_header(b"Pixel", false, SCRCPY_CODEC_ID_H264);
        stream.extend_from_slice(&0u64.to_be_bytes());
        stream.extend_from_slice(&((SCRCPY_MAX_PACKET_BYTES as u32) + 1).to_be_bytes());

        let mut parser = ScrcpyVideoParser::new(false);
        let err = parser
            .feed_bytes(&stream, |_| {}, |_| {})
            .expect_err("oversized packet must fail");
        assert!(err.contains("Corrupt video packet length"));
    }

    #[test]
    fn scrcpy_audio_parser_handles_pcm_alignment_and_disabled() {
        let mut stream = Vec::new();
        stream.extend_from_slice(&SCRCPY_CODEC_ID_RAW.to_be_bytes());
        // 10 bytes -> aligned down to 8 bytes (2 stereo 16-bit frames)
        stream.extend_from_slice(&build_scrcpy_frame_packet(&[1u8; 10], 20_000, false, false));

        let mut parser = ScrcpyAudioParser::new();
        let mut pkts = Vec::new();
        parser
            .feed_bytes(&stream, |_| panic!("unexpected disable"), |p| {
                pkts.push((p.pcm_s16le.to_vec(), p.pts_ns));
            })
            .expect("audio feed should succeed");
        assert_eq!(pkts.len(), 1);
        assert_eq!(pkts[0].0.len(), 8);
        assert_eq!(pkts[0].1, 20_000_000);

        // Disabled codec header
        let mut p2 = ScrcpyAudioParser::new();
        let mut disabled_err = None;
        p2.feed_bytes(&SCRCPY_STREAM_ERROR_CODE.to_be_bytes(), |e| disabled_err = Some(e), |_| {})
            .expect("disabled code should not fail");
        assert!(p2.is_disabled_by_device());
        assert_eq!(disabled_err, Some(true));
    }

    #[test]
    fn aoa_parser_resyncs_past_stale_usb_bytes() {
        let mut stream = vec![0xDE, 0xAD, 0xBE, 0xEF, 0x42]; // stale FIFO garbage
        let mut hello = vec![0u8; 76];
        hello[0..7].copy_from_slice(b"Pixel 9");
        hello[64..68].copy_from_slice(&35u32.to_be_bytes());
        hello[68..72].copy_from_slice(&2400u32.to_be_bytes());
        hello[72..76].copy_from_slice(&1080u32.to_be_bytes());
        stream.extend_from_slice(&build_tjcap_aoa_stream_packet(AOA_PKT_HELLO_DEVICE_META, 0, &hello));
        stream.extend_from_slice(&build_tjcap_aoa_stream_packet(AOA_PKT_AUDIO_PCM_S16LE, 10_000, &[7u8; 16]));

        let mut parser = TjCapAoaParser::new();
        let mut got_hello = false;
        let mut audio_count = 0usize;
        parser
            .feed_usb_bulk_bytes(
                &stream,
                |model, sdk, w, h| {
                    assert_eq!(model, "Pixel 9");
                    assert_eq!(sdk, 35);
                    assert_eq!((w, h), (2400, 1080));
                    got_hello = true;
                },
                |_| {},
                |a| {
                    assert_eq!(a.pcm_s16le.len(), 16);
                    assert_eq!(a.pts_ns, 10_000_000);
                    audio_count += 1;
                },
                |_| {},
            )
            .expect("AOA parser should resync and parse");
        assert!(got_hello);
        assert_eq!(audio_count, 1);
    }
}
