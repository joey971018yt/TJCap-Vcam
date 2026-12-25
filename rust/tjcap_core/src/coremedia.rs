//! CoreMedia / QuickTime USB (Valeria) binary protocol codec and H.264 SPS / AVCC utilities.
//!
//! Pure-Rust, zero-dependency, bounds-checked implementation matching the exact
//! wire layout expected by iOS QuickTime (`usbmux` / QuickTime Movie Recording)
//! and `CoreMediaCodec`.

/// CoreMedia / QuickTime USB (Valeria) Little-Endian FourCC constants.
pub mod magic {
    pub const PING: u32 = 0x7069_6E67; // 'ping' -> wire LE: 67 6E 69 70
    pub const SYNC: u32 = 0x7379_6E63; // 'sync'
    pub const RPLY: u32 = 0x7270_6C79; // 'rply'
    pub const ASYN: u32 = 0x6173_796E; // 'asyn'

    // SYNC subtypes
    pub const CWPA: u32 = 0x6377_7061; // 'cwpa'
    pub const AFMT: u32 = 0x6166_6D74; // 'afmt'
    pub const CVRP: u32 = 0x6376_7270; // 'cvrp'
    pub const CLOK: u32 = 0x636C_6F6B; // 'clok'
    pub const TIME: u32 = 0x7469_6D65; // 'time'
    pub const SKEW: u32 = 0x736B_6577; // 'skew'
    pub const OG: u32 = 0x676F_2120; // 'go! ' -> wire LE: 20 21 6F 67
    pub const STOP: u32 = 0x7374_6F70; // 'stop'

    // ASYN subtypes
    pub const HPD1: u32 = 0x6870_6431; // 'hpd1'
    pub const HPD0: u32 = 0x6870_6430; // 'hpd0'
    pub const HPA1: u32 = 0x6870_6131; // 'hpa1'
    pub const HPA0: u32 = 0x6870_6130; // 'hpa0'
    pub const FEED: u32 = 0x6665_6564; // 'feed'
    pub const EAT: u32 = 0x6561_7421; // 'eat!'
    pub const NEED: u32 = 0x6E65_6564; // 'need'
    pub const SPRP: u32 = 0x7370_7270; // 'sprp'
    pub const SRAT: u32 = 0x7372_6174; // 'srat'
    pub const TBAS: u32 = 0x7462_6173; // 'tbas'
    pub const TJMP: u32 = 0x746A_6D70; // 'tjmp'
    pub const RELS: u32 = 0x7265_6C73; // 'rels'

    // TLV / Dictionary / SampleBuffer markers
    pub const DICT: u32 = 0x6469_6374; // 'dict'
    pub const KEYV: u32 = 0x6B65_7976; // 'keyv'
    pub const STRK: u32 = 0x7374_726B; // 'strk'
    pub const IDXK: u32 = 0x6964_786B; // 'idxk'
    pub const BULV: u32 = 0x6275_6C76; // 'bulv'
    pub const STRV: u32 = 0x7374_7276; // 'strv'
    pub const DATV: u32 = 0x6461_7476; // 'datv'
    pub const NMBV: u32 = 0x6E6D_6276; // 'nmbv'

    pub const FDSC: u32 = 0x6664_7363; // 'fdsc'
    pub const MDIA: u32 = 0x6D64_6961; // 'mdia'
    pub const VIDE: u32 = 0x7669_6465; // 'vide'
    pub const SOUN: u32 = 0x736F_756E; // 'soun'
    pub const VDIM: u32 = 0x7664_696D; // 'vdim'
    pub const CODC: u32 = 0x636F_6463; // 'codc'
    pub const AVC1: u32 = 0x6176_6331; // 'avc1'
    pub const EXTN: u32 = 0x6578_746E; // 'extn'
    pub const ASBD: u32 = 0x6173_6264; // 'asbd'
    pub const LPCM: u32 = 0x6C70_636D; // 'lpcm'

    pub const SBUF: u32 = 0x7362_7566; // 'sbuf'
    pub const OPTS: u32 = 0x6F70_7473; // 'opts'
    pub const STIA: u32 = 0x7374_6961; // 'stia'
    pub const SDAT: u32 = 0x7364_6174; // 'sdat'
    pub const SATT: u32 = 0x7361_7474; // 'satt'
    pub const SARY: u32 = 0x7361_7279; // 'sary'
    pub const SSIZ: u32 = 0x7373_697A; // 'ssiz'
    pub const NSMP: u32 = 0x6E73_6D70; // 'nsmp'

    pub const EMPTY_CF_TYPE: u64 = 1;
}

const MAX_DICT_RECURSION_DEPTH: usize = 16;

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct CmTime {
    pub value: u64,
    pub timescale: u32,
    pub flags: u32,
    pub epoch: u64,
}

impl Default for CmTime {
    fn default() -> Self {
        Self {
            value: 0,
            timescale: 1_000_000_000,
            flags: 1,
            epoch: 0,
        }
    }
}

impl CmTime {
    pub fn seconds(&self) -> f64 {
        if self.timescale > 0 {
            (self.value as f64) / (self.timescale as f64)
        } else {
            0.0
        }
    }
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct NsNumber {
    /// 3 = UInt32, 4 = UInt64, 5 = SInt32, 6 = Float64
    pub kind: u8,
    pub u32_val: u32,
    pub u64_val: u64,
    pub f64_val: f64,
}

impl Default for NsNumber {
    fn default() -> Self {
        Self::from_u32(0)
    }
}

impl NsNumber {
    pub const KIND_U32: u8 = 3;
    pub const KIND_U64: u8 = 4;
    pub const KIND_S32: u8 = 5;
    pub const KIND_F64: u8 = 6;

    pub fn from_u32(v: u32) -> Self {
        Self {
            kind: Self::KIND_U32,
            u32_val: v,
            u64_val: 0,
            f64_val: 0.0,
        }
    }

    pub fn from_u64(v: u64) -> Self {
        Self {
            kind: Self::KIND_U64,
            u32_val: 0,
            u64_val: v,
            f64_val: 0.0,
        }
    }

    pub fn from_f64(v: f64) -> Self {
        Self {
            kind: Self::KIND_F64,
            u32_val: 0,
            u64_val: 0,
            f64_val: v,
        }
    }
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct AudioStreamBasicDescription {
    pub sample_rate: f64,
    pub format_id: u32,
    pub format_flags: u32,
    pub bytes_per_packet: u32,
    pub frames_per_packet: u32,
    pub bytes_per_frame: u32,
    pub channels_per_frame: u32,
    pub bits_per_channel: u32,
    pub reserved: u32,
}

impl Default for AudioStreamBasicDescription {
    fn default() -> Self {
        Self {
            sample_rate: 48000.0,
            format_id: magic::LPCM,
            format_flags: 12,
            bytes_per_packet: 4,
            frames_per_packet: 1,
            bytes_per_frame: 4,
            channels_per_frame: 2,
            bits_per_channel: 16,
            reserved: 0,
        }
    }
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct AvcDecoderConfig {
    pub nal_length_size: u8,
    pub sps_list: Vec<Vec<u8>>,
    pub pps_list: Vec<Vec<u8>>,
    pub width: u32,
    pub height: u32,
}

impl Default for AvcDecoderConfig {
    fn default() -> Self {
        Self {
            nal_length_size: 4,
            sps_list: Vec::new(),
            pps_list: Vec::new(),
            width: 0,
            height: 0,
        }
    }
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct FormatDescription {
    pub media_type: u32,
    pub width: u32,
    pub height: u32,
    pub codec: u32,
    pub avc_config: AvcDecoderConfig,
    pub asbd: AudioStreamBasicDescription,
}

#[derive(Clone, Debug, PartialEq)]
pub struct SampleBufferView {
    pub pts: CmTime,
    pub num_samples: u32,
    pub format_description: Option<FormatDescription>,
    /// Byte offset and length inside the caller's input buffer for zero-copy `sdat` slicing.
    pub sample_data_offset: usize,
    pub sample_data_len: usize,
}

#[derive(Clone, Debug, PartialEq)]
pub struct SampleBufferData {
    pub pts: CmTime,
    pub num_samples: u32,
    pub format_description: Option<FormatDescription>,
    pub sample_data_offset: usize,
    pub sample_data_len: usize,
    pub sample_sizes: Vec<u32>,
}

#[derive(Clone, Debug, PartialEq)]
pub enum DictValue {
    Bool(bool),
    Number(NsNumber),
    String(Vec<u8>),
    Data(Vec<u8>),
    Dict(StringDict),
    FormatDesc(Box<FormatDescription>),
}

#[derive(Clone, Debug, PartialEq)]
pub struct StringDictEntry {
    pub key: Vec<u8>,
    pub value: DictValue,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct StringDict {
    pub entries: Vec<StringDictEntry>,
}

#[inline]
pub fn read_u32_le(buf: &[u8], offset: usize) -> Option<u32> {
    let end = offset.checked_add(4)?;
    let slice = buf.get(offset..end)?;
    Some(u32::from_le_bytes([slice[0], slice[1], slice[2], slice[3]]))
}

#[inline]
pub fn read_u64_le(buf: &[u8], offset: usize) -> Option<u64> {
    let end = offset.checked_add(8)?;
    let slice = buf.get(offset..end)?;
    Some(u64::from_le_bytes([
        slice[0], slice[1], slice[2], slice[3], slice[4], slice[5], slice[6], slice[7],
    ]))
}

#[inline]
pub fn read_f64_le(buf: &[u8], offset: usize) -> Option<f64> {
    Some(f64::from_bits(read_u64_le(buf, offset)?))
}

#[inline]
pub fn write_u32_le(out: &mut Vec<u8>, v: u32) {
    out.extend_from_slice(&v.to_le_bytes());
}

#[inline]
pub fn write_u64_le(out: &mut Vec<u8>, v: u64) {
    out.extend_from_slice(&v.to_le_bytes());
}

#[inline]
pub fn write_f64_le(out: &mut Vec<u8>, v: f64) {
    out.extend_from_slice(&v.to_bits().to_le_bytes());
}

struct BitReader<'a> {
    data: &'a [u8],
    byte_pos: usize,
    bit_pos: u8,
}

impl<'a> BitReader<'a> {
    fn new(data: &'a [u8]) -> Self {
        Self {
            data,
            byte_pos: 0,
            bit_pos: 0,
        }
    }

    fn read_bit(&mut self) -> Option<u32> {
        let byte = *self.data.get(self.byte_pos)?;
        let out = u32::from((byte >> (7 - self.bit_pos)) & 1);
        self.bit_pos += 1;
        if self.bit_pos == 8 {
            self.bit_pos = 0;
            self.byte_pos += 1;
        }
        Some(out)
    }

    fn read_bits(&mut self, count: usize) -> Option<u32> {
        if count > 32 {
            return None;
        }
        let mut out: u32 = 0;
        for _ in 0..count {
            let b = self.read_bit()?;
            out = (out << 1) | b;
        }
        Some(out)
    }

    fn read_ue(&mut self) -> Option<u32> {
        let mut leading_zeros: usize = 0;
        loop {
            let b = self.read_bit()?;
            if b == 1 {
                break;
            }
            leading_zeros += 1;
            if leading_zeros > 31 {
                return None;
            }
        }
        if leading_zeros == 0 {
            return Some(0);
        }
        let suffix = self.read_bits(leading_zeros)?;
        let base = (1u32 << leading_zeros) - 1;
        base.checked_add(suffix)
    }

    fn read_se(&mut self) -> Option<i32> {
        let code_num = self.read_ue()?;
        let abs_val = ((u64::from(code_num) + 1) >> 1) as i64;
        let signed = if (code_num & 1) != 0 {
            abs_val
        } else {
            -abs_val
        };
        i32::try_from(signed).ok()
    }
}

fn remove_emulation_prevention_bytes(nal: &[u8]) -> Vec<u8> {
    let mut rbsp = Vec::with_capacity(nal.len());
    let mut i = 0;
    while i < nal.len() {
        if i + 2 < nal.len() && nal[i] == 0x00 && nal[i + 1] == 0x00 && nal[i + 2] == 0x03 {
            rbsp.push(0x00);
            rbsp.push(0x00);
            i += 3;
        } else {
            rbsp.push(nal[i]);
            i += 1;
        }
    }
    rbsp
}

fn skip_scaling_list(br: &mut BitReader<'_>, size_of_scaling_list: usize) -> Option<()> {
    let mut last_scale: i32 = 8;
    let mut next_scale: i32 = 8;
    for _ in 0..size_of_scaling_list {
        if next_scale != 0 {
            let delta_scale = br.read_se()?;
            next_scale = (last_scale.wrapping_add(delta_scale).wrapping_add(256)).rem_euclid(256);
        }
        last_scale = if next_scale == 0 {
            last_scale
        } else {
            next_scale
        };
    }
    Some(())
}

/// Parses an H.264 SPS NALU (raw or Annex-B 3/4-byte start-code prefixed) and returns `(width, height)`.
pub fn parse_h264_sps_dimensions(sps_nalu: &[u8]) -> Option<(u32, u32)> {
    if sps_nalu.is_empty() {
        return None;
    }
    let offset = if sps_nalu.len() >= 4
        && sps_nalu[0] == 0
        && sps_nalu[1] == 0
        && sps_nalu[2] == 0
        && sps_nalu[3] == 1
    {
        4
    } else if sps_nalu.len() >= 3 && sps_nalu[0] == 0 && sps_nalu[1] == 0 && sps_nalu[2] == 1 {
        3
    } else {
        0
    };
    if offset >= sps_nalu.len() || (sps_nalu[offset] & 0x1F) != 7 {
        return None;
    }
    let rbsp = remove_emulation_prevention_bytes(&sps_nalu[offset + 1..]);
    if rbsp.len() < 4 {
        return None;
    }

    let mut br = BitReader::new(&rbsp);
    let profile_idc = br.read_bits(8)?;
    let _constraint_flags = br.read_bits(8)?;
    let _level_idc = br.read_bits(8)?;
    let _seq_parameter_set_id = br.read_ue()?;

    let mut chroma_format_idc: u32 = 1;
    let mut separate_colour_plane_flag: u32 = 0;
    if matches!(
        profile_idc,
        100 | 110 | 122 | 244 | 44 | 83 | 86 | 118 | 128 | 138 | 139 | 134 | 135
    ) {
        chroma_format_idc = br.read_ue()?;
        if chroma_format_idc == 3 {
            separate_colour_plane_flag = br.read_bit()?;
        }
        let _bit_depth_luma_minus8 = br.read_ue()?;
        let _bit_depth_chroma_minus8 = br.read_ue()?;
        let _qpprime_y_zero_transform_bypass_flag = br.read_bit()?;
        let seq_scaling_matrix_present_flag = br.read_bit()?;
        if seq_scaling_matrix_present_flag != 0 {
            let count = if chroma_format_idc != 3 { 8 } else { 12 };
            for i in 0..count {
                let present = br.read_bit()?;
                if present != 0 {
                    skip_scaling_list(&mut br, if i < 6 { 16 } else { 64 })?;
                }
            }
        }
    }

    let _log2_max_frame_num_minus4 = br.read_ue()?;
    let pic_order_cnt_type = br.read_ue()?;
    if pic_order_cnt_type == 0 {
        let _log2_max_poc_lsb_minus4 = br.read_ue()?;
    } else if pic_order_cnt_type == 1 {
        let _delta_pic_order_always_zero_flag = br.read_bit()?;
        let _offset_for_non_ref_pic = br.read_se()?;
        let _offset_for_top_to_bottom_field = br.read_se()?;
        let num_ref_frames_in_poc_cycle = br.read_ue()?;
        // ISO/IEC 14496-10 limits num_ref_frames_in_pic_order_cnt_cycle to 0..=255
        if num_ref_frames_in_poc_cycle > 255 {
            return None;
        }
        for _ in 0..num_ref_frames_in_poc_cycle {
            let _dummy = br.read_se()?;
        }
    }

    let _max_num_ref_frames = br.read_ue()?;
    let _gaps_in_frame_num_value_allowed_flag = br.read_bit()?;
    let pic_width_in_mbs_minus1 = br.read_ue()?;
    let pic_height_in_map_units_minus1 = br.read_ue()?;
    let frame_mbs_only_flag = br.read_bit()?;
    if frame_mbs_only_flag == 0 {
        let _mb_adaptive_frame_field_flag = br.read_bit()?;
    }
    let _direct_8x8_inference_flag = br.read_bit()?;
    let frame_cropping_flag = br.read_bit()?;

    let (crop_left, crop_right, crop_top, crop_bottom) = if frame_cropping_flag != 0 {
        (br.read_ue()?, br.read_ue()?, br.read_ue()?, br.read_ue()?)
    } else {
        (0, 0, 0, 0)
    };

    let chroma_array_type = if separate_colour_plane_flag == 0 {
        chroma_format_idc
    } else {
        0
    };
    let (crop_unit_x, crop_unit_y) = match chroma_array_type {
        1 => (2u32, 2u32 * (2 - frame_mbs_only_flag)),
        2 => (2u32, 2 - frame_mbs_only_flag),
        _ => (1u32, 2 - frame_mbs_only_flag),
    };

    let raw_w = pic_width_in_mbs_minus1.checked_add(1)?.checked_mul(16)?;
    let raw_h = (2 - frame_mbs_only_flag)
        .checked_mul(pic_height_in_map_units_minus1.checked_add(1)?)?
        .checked_mul(16)?;
    let sub_w = crop_unit_x.checked_mul(crop_left.checked_add(crop_right)?)?;
    let sub_h = crop_unit_y.checked_mul(crop_top.checked_add(crop_bottom)?)?;
    if sub_w >= raw_w || sub_h >= raw_h {
        return None;
    }

    Some((raw_w - sub_w, raw_h - sub_h))
}

/// Parses an ISO/IEC 14496-15 `AVCDecoderConfigurationRecord` (`avcC`).
pub fn parse_avcc(data: &[u8]) -> Option<AvcDecoderConfig> {
    if data.len() < 7 || data[0] != 1 {
        return None;
    }
    let mut cfg = AvcDecoderConfig {
        nal_length_size: (data[4] & 0x03) + 1,
        ..AvcDecoderConfig::default()
    };
    let num_sps = data[5] & 0x1F;
    let mut pos: usize = 6;
    for _ in 0..num_sps {
        let len_end = pos.checked_add(2)?;
        if len_end > data.len() {
            return None;
        }
        let sps_len = usize::from(u16::from_be_bytes([data[pos], data[pos + 1]]));
        pos = len_end;
        let sps_end = pos.checked_add(sps_len)?;
        if sps_end > data.len() {
            return None;
        }
        let sps = data[pos..sps_end].to_vec();
        if let Some((w, h)) = parse_h264_sps_dimensions(&sps) {
            cfg.width = w;
            cfg.height = h;
        }
        cfg.sps_list.push(sps);
        pos = sps_end;
    }
    if pos < data.len() {
        let num_pps = data[pos];
        pos += 1;
        for _ in 0..num_pps {
            let len_end = pos.checked_add(2)?;
            if len_end > data.len() {
                return None;
            }
            let pps_len = usize::from(u16::from_be_bytes([data[pos], data[pos + 1]]));
            pos = len_end;
            let pps_end = pos.checked_add(pps_len)?;
            if pps_end > data.len() {
                return None;
            }
            cfg.pps_list.push(data[pos..pps_end].to_vec());
            pos = pps_end;
        }
    }
    Some(cfg)
}

/// Converts length-prefixed AVCC sample bytes into Annex-B (`00 00 00 01`) into `out`,
/// returning `true` if the sample contains an IDR (NAL type 5) slice.
pub fn convert_avcc_to_annexb_into(
    avcc_sample: &[u8],
    nal_length_size: u8,
    sps_slices: &[&[u8]],
    pps_slices: &[&[u8]],
    only_prepend_on_idr: bool,
    out: &mut Vec<u8>,
) -> bool {
    const START_CODE: [u8; 4] = [0x00, 0x00, 0x00, 0x01];

    let nls = if nal_length_size == 0 || nal_length_size > 4 {
        4usize
    } else {
        usize::from(nal_length_size)
    };

    let mut is_idr = false;
    let mut scan = 0usize;
    while scan.saturating_add(nls) <= avcc_sample.len() {
        let mut nalu_len: usize = 0;
        for &b in &avcc_sample[scan..scan + nls] {
            nalu_len = (nalu_len << 8) | usize::from(b);
        }
        scan += nls;
        if nalu_len == 0 || nalu_len > avcc_sample.len().saturating_sub(scan) {
            break;
        }
        if (avcc_sample[scan] & 0x1F) == 5 {
            is_idr = true;
        }
        scan += nalu_len;
    }

    let has_params = !sps_slices.is_empty() || !pps_slices.is_empty();
    let should_prepend = has_params && (!only_prepend_on_idr || is_idr);

    let mut extra_bytes = 64usize;
    if should_prepend {
        for sps in sps_slices {
            extra_bytes = extra_bytes.saturating_add(4 + sps.len());
        }
        for pps in pps_slices {
            extra_bytes = extra_bytes.saturating_add(4 + pps.len());
        }
    }
    out.clear();
    out.reserve(avcc_sample.len().saturating_add(extra_bytes));

    if should_prepend {
        for sps in sps_slices {
            out.extend_from_slice(&START_CODE);
            out.extend_from_slice(sps);
        }
        for pps in pps_slices {
            out.extend_from_slice(&START_CODE);
            out.extend_from_slice(pps);
        }
    }

    let mut pos = 0usize;
    while pos.saturating_add(nls) <= avcc_sample.len() {
        let mut nalu_len: usize = 0;
        for &b in &avcc_sample[pos..pos + nls] {
            nalu_len = (nalu_len << 8) | usize::from(b);
        }
        pos += nls;
        if nalu_len == 0 || nalu_len > avcc_sample.len().saturating_sub(pos) {
            break;
        }
        out.extend_from_slice(&START_CODE);
        out.extend_from_slice(&avcc_sample[pos..pos + nalu_len]);
        pos += nalu_len;
    }

    is_idr
}

pub fn convert_avcc_config_to_annexb_into(
    avcc_sample: &[u8],
    nal_length_size: u8,
    prepend: Option<&AvcDecoderConfig>,
    only_prepend_on_idr: bool,
    out: &mut Vec<u8>,
) -> bool {
    if let Some(cfg) = prepend {
        let sps_refs: Vec<&[u8]> = cfg.sps_list.iter().map(Vec::as_slice).collect();
        let pps_refs: Vec<&[u8]> = cfg.pps_list.iter().map(Vec::as_slice).collect();
        convert_avcc_to_annexb_into(
            avcc_sample,
            nal_length_size,
            &sps_refs,
            &pps_refs,
            only_prepend_on_idr,
            out,
        )
    } else {
        convert_avcc_to_annexb_into(
            avcc_sample,
            nal_length_size,
            &[],
            &[],
            only_prepend_on_idr,
            out,
        )
    }
}

pub fn serialize_cmtime(t: &CmTime) -> [u8; 24] {
    let mut out = [0u8; 24];
    out[0..8].copy_from_slice(&t.value.to_le_bytes());
    out[8..12].copy_from_slice(&t.timescale.to_le_bytes());
    out[12..16].copy_from_slice(&t.flags.to_le_bytes());
    out[16..24].copy_from_slice(&t.epoch.to_le_bytes());
    out
}

pub fn parse_cmtime(data: &[u8]) -> Option<CmTime> {
    if data.len() < 24 {
        return None;
    }
    Some(CmTime {
        value: read_u64_le(data, 0)?,
        timescale: read_u32_le(data, 8)?,
        flags: read_u32_le(data, 12)?,
        epoch: read_u64_le(data, 16)?,
    })
}

pub fn serialize_nsnumber(num: &NsNumber) -> Vec<u8> {
    let mut out = Vec::with_capacity(9);
    out.push(num.kind);
    match num.kind {
        NsNumber::KIND_U32 | NsNumber::KIND_S32 => write_u32_le(&mut out, num.u32_val),
        NsNumber::KIND_U64 => write_u64_le(&mut out, num.u64_val),
        NsNumber::KIND_F64 => write_f64_le(&mut out, num.f64_val),
        _ => write_u32_le(&mut out, num.u32_val),
    }
    out
}

pub fn parse_nsnumber(data: &[u8]) -> Option<NsNumber> {
    let spec = *data.first()?;
    match spec {
        NsNumber::KIND_U32 | NsNumber::KIND_S32 => {
            if data.len() < 5 {
                return None;
            }
            Some(NsNumber {
                kind: spec,
                u32_val: read_u32_le(data, 1)?,
                u64_val: 0,
                f64_val: 0.0,
            })
        }
        NsNumber::KIND_U64 => {
            if data.len() < 9 {
                return None;
            }
            Some(NsNumber::from_u64(read_u64_le(data, 1)?))
        }
        NsNumber::KIND_F64 => {
            if data.len() < 9 {
                return None;
            }
            Some(NsNumber::from_f64(read_f64_le(data, 1)?))
        }
        _ => None,
    }
}

pub fn serialize_audio_stream_ranged_description(asbd: &AudioStreamBasicDescription) -> [u8; 56] {
    let mut out = [0u8; 56];
    out[0..8].copy_from_slice(&asbd.sample_rate.to_bits().to_le_bytes());
    out[8..12].copy_from_slice(&asbd.format_id.to_le_bytes());
    out[12..16].copy_from_slice(&asbd.format_flags.to_le_bytes());
    out[16..20].copy_from_slice(&asbd.bytes_per_packet.to_le_bytes());
    out[20..24].copy_from_slice(&asbd.frames_per_packet.to_le_bytes());
    out[24..28].copy_from_slice(&asbd.bytes_per_frame.to_le_bytes());
    out[28..32].copy_from_slice(&asbd.channels_per_frame.to_le_bytes());
    out[32..36].copy_from_slice(&asbd.bits_per_channel.to_le_bytes());
    out[36..40].copy_from_slice(&asbd.reserved.to_le_bytes());
    // AudioValueRange mSampleRateRange (min, max)
    out[40..48].copy_from_slice(&asbd.sample_rate.to_bits().to_le_bytes());
    out[48..56].copy_from_slice(&asbd.sample_rate.to_bits().to_le_bytes());
    out
}

pub fn parse_audio_stream_basic_description(data: &[u8]) -> Option<AudioStreamBasicDescription> {
    if data.len() < 40 {
        return None;
    }
    Some(AudioStreamBasicDescription {
        sample_rate: read_f64_le(data, 0)?,
        format_id: read_u32_le(data, 8)?,
        format_flags: read_u32_le(data, 12)?,
        bytes_per_packet: read_u32_le(data, 16)?,
        frames_per_packet: read_u32_le(data, 20)?,
        bytes_per_frame: read_u32_le(data, 24)?,
        channels_per_frame: read_u32_le(data, 28)?,
        bits_per_channel: read_u32_le(data, 32)?,
        reserved: read_u32_le(data, 36)?,
    })
}

fn find_avcc_in_index_dict(data: &[u8], expected_magic: u32, depth: usize) -> Option<&[u8]> {
    if depth >= MAX_DICT_RECURSION_DEPTH || data.len() < 8 {
        return None;
    }
    let total_len = read_u32_le(data, 0)? as usize;
    let magic_val = read_u32_le(data, 4)?;
    if total_len < 8 || total_len > data.len() || magic_val != expected_magic {
        return None;
    }
    let mut pos = 8usize;
    while pos.saturating_add(8) <= total_len {
        let kv_len = read_u32_le(data, pos)? as usize;
        let kv_magic = read_u32_le(data, pos + 4)?;
        let kv_end = match pos.checked_add(kv_len) {
            Some(e) if kv_len >= 20 && e <= total_len && kv_magic == magic::KEYV => e,
            _ => break,
        };
        let k_len = read_u32_le(data, pos + 8)? as usize;
        let k_magic = read_u32_le(data, pos + 12)?;

        if k_magic == magic::IDXK && (k_len == 10 || k_len == 12) {
            if let Some(val_off) = pos.checked_add(8).and_then(|x| x.checked_add(k_len)) {
                if val_off.saturating_add(8) <= kv_end {
                    let idx_key: u32 = if k_len == 10 {
                        u32::from(u16::from_le_bytes([data[pos + 16], data[pos + 17]]))
                    } else {
                        read_u32_le(data, pos + 16)?
                    };
                    let v_len = read_u32_le(data, val_off)? as usize;
                    let v_magic = read_u32_le(data, val_off + 4)?;
                    if let Some(v_end) = val_off.checked_add(v_len) {
                        if v_len >= 8 && v_end <= kv_end {
                            if idx_key == 105 && v_magic == magic::DATV {
                                return Some(&data[val_off + 8..v_end]);
                            }
                            if v_magic == magic::DICT {
                                if let Some(nested) = find_avcc_in_index_dict(
                                    &data[val_off..v_end],
                                    magic::DICT,
                                    depth + 1,
                                ) {
                                    return Some(nested);
                                }
                            }
                        }
                    }
                }
            }
        } else if k_magic == magic::STRK && k_len >= 8 {
            if let Some(val_off) = pos.checked_add(8).and_then(|x| x.checked_add(k_len)) {
                if val_off.saturating_add(8) <= kv_end {
                    let key_bytes = &data[pos + 16..val_off];
                    let v_len = read_u32_le(data, val_off)? as usize;
                    let v_magic = read_u32_le(data, val_off + 4)?;
                    if let Some(v_end) = val_off.checked_add(v_len) {
                        if v_len >= 8 && v_end <= kv_end {
                            if key_bytes == b"avcC" && v_magic == magic::DATV {
                                return Some(&data[val_off + 8..v_end]);
                            }
                            if v_magic == magic::DICT {
                                if let Some(nested) = find_avcc_in_index_dict(
                                    &data[val_off..v_end],
                                    magic::DICT,
                                    depth + 1,
                                ) {
                                    return Some(nested);
                                }
                            }
                        }
                    }
                }
            }
        }
        pos = kv_end;
    }
    None
}

pub fn parse_format_description(data: &[u8]) -> Option<FormatDescription> {
    if data.len() < 20 {
        return None;
    }
    let total_len = read_u32_le(data, 0)? as usize;
    let m = read_u32_le(data, 4)?;
    if m != magic::FDSC || total_len < 20 || total_len > data.len() {
        return None;
    }
    let mut fd = FormatDescription::default();
    let mut pos = 8usize;
    while pos.saturating_add(8) <= total_len {
        let sub_len = read_u32_le(data, pos)? as usize;
        let sub_magic = read_u32_le(data, pos + 4)?;
        let sub_end = match pos.checked_add(sub_len) {
            Some(e) if sub_len >= 8 && e <= total_len => e,
            _ => break,
        };
        if sub_magic == magic::MDIA && sub_len >= 12 {
            fd.media_type = read_u32_le(data, pos + 8)?;
        } else if sub_magic == magic::VDIM && sub_len >= 16 {
            fd.width = read_u32_le(data, pos + 8)?;
            fd.height = read_u32_le(data, pos + 12)?;
        } else if sub_magic == magic::CODC && sub_len >= 12 {
            fd.codec = read_u32_le(data, pos + 8)?;
        } else if sub_magic == magic::ASBD && sub_len >= 48 {
            if let Some(asbd) = parse_audio_stream_basic_description(&data[pos + 8..sub_end]) {
                fd.asbd = asbd;
            }
        } else if sub_magic == magic::EXTN {
            if let Some(avcc_raw) = find_avcc_in_index_dict(&data[pos..sub_end], magic::EXTN, 0) {
                if let Some(parsed_avcc) = parse_avcc(avcc_raw) {
                    if parsed_avcc.width > 0 && parsed_avcc.height > 0 {
                        fd.width = parsed_avcc.width;
                        fd.height = parsed_avcc.height;
                    }
                    fd.avc_config = parsed_avcc;
                }
            }
        }
        pos = sub_end;
    }
    Some(fd)
}

pub fn serialize_string_dict(dict: &StringDict) -> Vec<u8> {
    let mut body = Vec::new();
    for entry in &dict.entries {
        let mut key_bytes = Vec::with_capacity(8 + entry.key.len());
        write_u32_le(&mut key_bytes, (entry.key.len() + 8) as u32);
        write_u32_le(&mut key_bytes, magic::STRK);
        key_bytes.extend_from_slice(&entry.key);

        let mut val_bytes = Vec::new();
        match &entry.value {
            DictValue::Bool(b) => {
                write_u32_le(&mut val_bytes, 9);
                write_u32_le(&mut val_bytes, magic::BULV);
                val_bytes.push(u8::from(*b));
            }
            DictValue::Number(n) => {
                let nb = serialize_nsnumber(n);
                write_u32_le(&mut val_bytes, (nb.len() + 8) as u32);
                write_u32_le(&mut val_bytes, magic::NMBV);
                val_bytes.extend_from_slice(&nb);
            }
            DictValue::String(s) => {
                write_u32_le(&mut val_bytes, (s.len() + 8) as u32);
                write_u32_le(&mut val_bytes, magic::STRV);
                val_bytes.extend_from_slice(s);
            }
            DictValue::Data(b) => {
                write_u32_le(&mut val_bytes, (b.len() + 8) as u32);
                write_u32_le(&mut val_bytes, magic::DATV);
                val_bytes.extend_from_slice(b);
            }
            DictValue::Dict(sub) => {
                val_bytes = serialize_string_dict(sub);
            }
            DictValue::FormatDesc(_) => {}
        }

        let kv_len = (8 + key_bytes.len() + val_bytes.len()) as u32;
        write_u32_le(&mut body, kv_len);
        write_u32_le(&mut body, magic::KEYV);
        body.extend_from_slice(&key_bytes);
        body.extend_from_slice(&val_bytes);
    }

    let mut out = Vec::with_capacity(8 + body.len());
    write_u32_le(&mut out, (8 + body.len()) as u32);
    write_u32_le(&mut out, magic::DICT);
    out.extend_from_slice(&body);
    out
}

pub fn parse_string_dict(data: &[u8]) -> Option<StringDict> {
    parse_string_dict_inner(data, 0)
}

fn parse_string_dict_inner(data: &[u8], depth: usize) -> Option<StringDict> {
    if depth >= MAX_DICT_RECURSION_DEPTH || data.len() < 8 {
        return None;
    }
    let total_len = read_u32_le(data, 0)? as usize;
    let m = read_u32_le(data, 4)?;
    if m != magic::DICT || total_len < 8 || total_len > data.len() {
        return None;
    }
    let mut dict = StringDict::default();
    let mut pos = 8usize;
    while pos.saturating_add(8) <= total_len {
        let kv_len = read_u32_le(data, pos)? as usize;
        let kv_magic = read_u32_le(data, pos + 4)?;
        let kv_end = pos.checked_add(kv_len)?;
        if kv_magic != magic::KEYV || kv_len < 16 || kv_end > total_len {
            return None;
        }
        let k_len = read_u32_le(data, pos + 8)? as usize;
        let k_magic = read_u32_le(data, pos + 12)?;
        let val_off = match pos.checked_add(8).and_then(|x| x.checked_add(k_len)) {
            Some(off) if k_magic == magic::STRK && k_len >= 8 && off.saturating_add(8) <= kv_end => {
                off
            }
            _ => {
                pos = kv_end;
                continue;
            }
        };
        let key = data[pos + 16..val_off].to_vec();
        let v_len = read_u32_le(data, val_off)? as usize;
        let v_magic = read_u32_le(data, val_off + 4)?;
        let v_end = val_off.checked_add(v_len)?;
        if v_len < 8 || v_end > kv_end {
            return None;
        }
        let v_span = &data[val_off..v_end];
        if v_magic == magic::BULV && v_len >= 9 {
            dict.entries.push(StringDictEntry {
                key,
                value: DictValue::Bool(v_span[8] != 0),
            });
        } else if v_magic == magic::NMBV {
            if let Some(n) = parse_nsnumber(&v_span[8..]) {
                dict.entries.push(StringDictEntry {
                    key,
                    value: DictValue::Number(n),
                });
            }
        } else if v_magic == magic::STRV {
            dict.entries.push(StringDictEntry {
                key,
                value: DictValue::String(v_span[8..].to_vec()),
            });
        } else if v_magic == magic::DATV {
            dict.entries.push(StringDictEntry {
                key,
                value: DictValue::Data(v_span[8..].to_vec()),
            });
        } else if v_magic == magic::DICT {
            if let Some(sub) = parse_string_dict_inner(v_span, depth + 1) {
                dict.entries.push(StringDictEntry {
                    key,
                    value: DictValue::Dict(sub),
                });
            }
        } else if v_magic == magic::FDSC {
            if let Some(fd) = parse_format_description(v_span) {
                dict.entries.push(StringDictEntry {
                    key,
                    value: DictValue::FormatDesc(Box::new(fd)),
                });
            }
        }
        pos = kv_end;
    }
    Some(dict)
}

pub fn parse_sample_buffer_view(data: &[u8]) -> Option<SampleBufferView> {
    if data.len() < 8 {
        return None;
    }
    let total_len = read_u32_le(data, 0)? as usize;
    let m = read_u32_le(data, 4)?;
    if m != magic::SBUF || total_len < 8 || total_len > data.len() {
        return None;
    }
    let mut sb = SampleBufferView {
        pts: CmTime::default(),
        num_samples: 0,
        format_description: None,
        sample_data_offset: 0,
        sample_data_len: 0,
    };
    let mut pos = 8usize;
    while pos.saturating_add(8) <= total_len {
        let atom_len = read_u32_le(data, pos)? as usize;
        let atom_magic = read_u32_le(data, pos + 4)?;
        let atom_end = match pos.checked_add(atom_len) {
            Some(e) if atom_len >= 8 && e <= total_len => e,
            _ => break,
        };
        if atom_magic == magic::OPTS && atom_len >= 32 {
            if let Some(t) = parse_cmtime(&data[pos + 8..pos + 32]) {
                sb.pts = t;
            }
        } else if atom_magic == magic::STIA && atom_len >= 80 {
            if sb.pts.value == 0 {
                if let Some(pts) = parse_cmtime(&data[pos + 32..pos + 56]) {
                    sb.pts = pts;
                }
            }
        } else if atom_magic == magic::NSMP && atom_len >= 12 {
            sb.num_samples = read_u32_le(data, pos + 8)?;
        } else if atom_magic == magic::FDSC {
            if let Some(fd) = parse_format_description(&data[pos..atom_end]) {
                sb.format_description = Some(fd);
            }
        } else if atom_magic == magic::SDAT {
            sb.sample_data_offset = pos + 8;
            sb.sample_data_len = atom_len - 8;
        }
        pos = atom_end;
    }
    Some(sb)
}

pub fn parse_sample_buffer(data: &[u8]) -> Option<SampleBufferData> {
    if data.len() < 8 {
        return None;
    }
    let total_len = read_u32_le(data, 0)? as usize;
    let m = read_u32_le(data, 4)?;
    if m != magic::SBUF || total_len < 8 || total_len > data.len() {
        return None;
    }
    let mut sb = SampleBufferData {
        pts: CmTime::default(),
        num_samples: 0,
        format_description: None,
        sample_data_offset: 0,
        sample_data_len: 0,
        sample_sizes: Vec::new(),
    };
    let mut pos = 8usize;
    while pos.saturating_add(8) <= total_len {
        let atom_len = read_u32_le(data, pos)? as usize;
        let atom_magic = read_u32_le(data, pos + 4)?;
        let atom_end = match pos.checked_add(atom_len) {
            Some(e) if atom_len >= 8 && e <= total_len => e,
            _ => break,
        };
        if atom_magic == magic::OPTS && atom_len >= 32 {
            if let Some(t) = parse_cmtime(&data[pos + 8..pos + 32]) {
                sb.pts = t;
            }
        } else if atom_magic == magic::STIA && atom_len >= 80 {
            if sb.pts.value == 0 {
                if let Some(pts) = parse_cmtime(&data[pos + 32..pos + 56]) {
                    sb.pts = pts;
                }
            }
        } else if atom_magic == magic::NSMP && atom_len >= 12 {
            sb.num_samples = read_u32_le(data, pos + 8)?;
        } else if atom_magic == magic::SSIZ && atom_len >= 12 {
            let count = (atom_len - 8) / 4;
            sb.sample_sizes.reserve(count);
            for i in 0..count {
                if let Some(sz) = read_u32_le(data, pos + 8 + i * 4) {
                    sb.sample_sizes.push(sz);
                }
            }
        } else if atom_magic == magic::FDSC {
            if let Some(fd) = parse_format_description(&data[pos..atom_end]) {
                sb.format_description = Some(fd);
            }
        } else if atom_magic == magic::SDAT {
            sb.sample_data_offset = pos + 8;
            sb.sample_data_len = atom_len - 8;
        }
        pos = atom_end;
    }
    Some(sb)
}

// ============================================================================
// QuickTime / Valeria Control Packet Builders
// ============================================================================

pub fn build_ping_packet() -> [u8; 16] {
    let mut out = [0u8; 16];
    out[0..4].copy_from_slice(&16u32.to_le_bytes());
    out[4..8].copy_from_slice(&magic::PING.to_le_bytes());
    out[8..12].copy_from_slice(&0u32.to_le_bytes());
    out[12..16].copy_from_slice(&1u32.to_le_bytes());
    out
}

pub fn build_hpd1_device_info_dict(
    valeria_clean_bar: bool,
    max_w: u32,
    max_h: u32,
) -> StringDict {
    let display_size = StringDict {
        entries: vec![
            StringDictEntry {
                key: b"Width".to_vec(),
                value: DictValue::Number(NsNumber::from_f64(f64::from(max_w))),
            },
            StringDictEntry {
                key: b"Height".to_vec(),
                value: DictValue::Number(NsNumber::from_f64(f64::from(max_h))),
            },
        ],
    };
    StringDict {
        entries: vec![
            StringDictEntry {
                key: b"Valeria".to_vec(),
                value: DictValue::Bool(valeria_clean_bar),
            },
            StringDictEntry {
                key: b"HEVCDecoderSupports444".to_vec(),
                value: DictValue::Bool(true),
            },
            StringDictEntry {
                key: b"DisplaySize".to_vec(),
                value: DictValue::Dict(display_size),
            },
        ],
    }
}

pub fn build_hpa1_device_info_dict() -> StringDict {
    let default_asbd = AudioStreamBasicDescription::default();
    let asbd_ranged = serialize_audio_stream_ranged_description(&default_asbd);

    StringDict {
        entries: vec![
            StringDictEntry {
                key: b"BufferAheadInterval".to_vec(),
                value: DictValue::Number(NsNumber::from_f64(0.07300000000000001)),
            },
            StringDictEntry {
                key: b"deviceUID".to_vec(),
                value: DictValue::String(b"Valeria".to_vec()),
            },
            StringDictEntry {
                key: b"ScreenLatency".to_vec(),
                value: DictValue::Number(NsNumber::from_f64(0.04)),
            },
            StringDictEntry {
                key: b"formats".to_vec(),
                value: DictValue::Data(asbd_ranged.to_vec()),
            },
            StringDictEntry {
                key: b"EDIDAC3Support".to_vec(),
                value: DictValue::Number(NsNumber::from_u32(0)),
            },
            StringDictEntry {
                key: b"deviceName".to_vec(),
                value: DictValue::String(b"Valeria".to_vec()),
            },
        ],
    }
}

pub fn build_asyn_dict_packet(subtype: u32, clock_ref: u64, dict: &StringDict) -> Vec<u8> {
    let dict_bytes = serialize_string_dict(dict);
    let mut out = Vec::with_capacity(20 + dict_bytes.len());
    write_u32_le(&mut out, (20 + dict_bytes.len()) as u32);
    write_u32_le(&mut out, magic::ASYN);
    write_u64_le(&mut out, clock_ref);
    write_u32_le(&mut out, subtype);
    out.extend_from_slice(&dict_bytes);
    out
}

pub fn build_asyn_need_packet(video_device_clock_ref: u64) -> [u8; 20] {
    let mut out = [0u8; 20];
    out[0..4].copy_from_slice(&20u32.to_le_bytes());
    out[4..8].copy_from_slice(&magic::ASYN.to_le_bytes());
    out[8..16].copy_from_slice(&video_device_clock_ref.to_le_bytes());
    out[16..20].copy_from_slice(&magic::NEED.to_le_bytes());
    out
}

pub fn build_asyn_hpd0_packet() -> [u8; 20] {
    let mut out = [0u8; 20];
    out[0..4].copy_from_slice(&20u32.to_le_bytes());
    out[4..8].copy_from_slice(&magic::ASYN.to_le_bytes());
    out[8..16].copy_from_slice(&magic::EMPTY_CF_TYPE.to_le_bytes());
    out[16..20].copy_from_slice(&magic::HPD0.to_le_bytes());
    out
}

pub fn build_asyn_hpa0_packet(audio_device_clock_ref: u64) -> [u8; 20] {
    let mut out = [0u8; 20];
    out[0..4].copy_from_slice(&20u32.to_le_bytes());
    out[4..8].copy_from_slice(&magic::ASYN.to_le_bytes());
    out[8..16].copy_from_slice(&audio_device_clock_ref.to_le_bytes());
    out[16..20].copy_from_slice(&magic::HPA0.to_le_bytes());
    out
}

pub fn build_rply_clock_ref(correlation_id: u64, local_clock_ref: u64) -> [u8; 28] {
    let mut out = [0u8; 28];
    out[0..4].copy_from_slice(&28u32.to_le_bytes());
    out[4..8].copy_from_slice(&magic::RPLY.to_le_bytes());
    out[8..16].copy_from_slice(&correlation_id.to_le_bytes());
    out[16..20].copy_from_slice(&0u32.to_le_bytes());
    out[20..28].copy_from_slice(&local_clock_ref.to_le_bytes());
    out
}

pub fn build_rply_afmt_ok(correlation_id: u64) -> Vec<u8> {
    let dict = StringDict {
        entries: vec![StringDictEntry {
            key: b"Error".to_vec(),
            value: DictValue::Number(NsNumber::from_u32(0)),
        }],
    };
    let dict_bytes = serialize_string_dict(&dict);
    let mut out = Vec::with_capacity(20 + dict_bytes.len());
    write_u32_le(&mut out, (20 + dict_bytes.len()) as u32);
    write_u32_le(&mut out, magic::RPLY);
    write_u64_le(&mut out, correlation_id);
    write_u32_le(&mut out, 0);
    out.extend_from_slice(&dict_bytes);
    out
}

pub fn build_rply_cmtime(correlation_id: u64, time: &CmTime) -> [u8; 44] {
    let t_bytes = serialize_cmtime(time);
    let mut out = [0u8; 44];
    out[0..4].copy_from_slice(&44u32.to_le_bytes());
    out[4..8].copy_from_slice(&magic::RPLY.to_le_bytes());
    out[8..16].copy_from_slice(&correlation_id.to_le_bytes());
    out[16..20].copy_from_slice(&0u32.to_le_bytes());
    out[20..44].copy_from_slice(&t_bytes);
    out
}

pub fn build_rply_skew(correlation_id: u64, skew_hz: f64) -> [u8; 28] {
    let mut out = [0u8; 28];
    out[0..4].copy_from_slice(&28u32.to_le_bytes());
    out[4..8].copy_from_slice(&magic::RPLY.to_le_bytes());
    out[8..16].copy_from_slice(&correlation_id.to_le_bytes());
    out[16..20].copy_from_slice(&0u32.to_le_bytes());
    out[20..28].copy_from_slice(&skew_hz.to_bits().to_le_bytes());
    out
}

pub fn build_rply_zero64(correlation_id: u64) -> [u8; 24] {
    let mut out = [0u8; 24];
    out[0..4].copy_from_slice(&24u32.to_le_bytes());
    out[4..8].copy_from_slice(&magic::RPLY.to_le_bytes());
    out[8..16].copy_from_slice(&correlation_id.to_le_bytes());
    out[16..24].copy_from_slice(&0u64.to_le_bytes());
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    fn hex_to_bytes(hex: &str) -> Vec<u8> {
        let mut out = Vec::new();
        let mut hi: Option<u8> = None;
        for b in hex.bytes() {
            let v = match b {
                b'0'..=b'9' => Some(b - b'0'),
                b'a'..=b'f' => Some(b - b'a' + 10),
                b'A'..=b'F' => Some(b - b'A' + 10),
                _ => None,
            };
            if let Some(nib) = v {
                if let Some(h) = hi.take() {
                    out.push((h << 4) | nib);
                } else {
                    hi = Some(nib);
                }
            }
        }
        out
    }

    #[test]
    fn exact_quicktime_wire_vectors() {
        assert_eq!(
            build_ping_packet().as_slice(),
            hex_to_bytes("10000000 676E6970 00000000 01000000").as_slice()
        );

        let valeria = StringDict {
            entries: vec![StringDictEntry {
                key: b"Valeria".to_vec(),
                value: DictValue::Bool(true),
            }],
        };
        let encoded = serialize_string_dict(&valeria);
        assert_eq!(
            encoded,
            hex_to_bytes(
                "28000000 74636964 20000000 7679656B 0F000000 6B727473 56616C65 726961 09000000 766C7562 01"
            )
        );
        let parsed = parse_string_dict(&encoded).expect("valid dict");
        assert_eq!(parsed, valeria);

        let corr_id = read_u64_le(&hex_to_bytes("809D2213 01000000"), 0).unwrap();
        assert_eq!(
            build_rply_afmt_ok(corr_id),
            hex_to_bytes(
                "3E000000 796C7072 809D2213 01000000 00000000 2A000000 74636964 \
                 22000000 7679656B 0D000000 6B727473 4572726F 720D0000 0076626D 6E030000 0000"
            )
        );
    }

    #[test]
    fn h264_sps_1080p_and_malformed_safety() {
        // Real 1920x1080 High profile SPS with cropping (1920x1088 -> 1920x1080)
        let sps_1080p = hex_to_bytes(
            "67640028 ACD94078 0227E5C0 44000003 00040000 0300F03C 60C658",
        );
        assert_eq!(parse_h264_sps_dimensions(&sps_1080p), Some((1920, 1080)));
        assert_eq!(parse_h264_sps_dimensions(&[]), None);
        assert_eq!(parse_h264_sps_dimensions(&[0x65, 0x00, 0x00, 0x00]), None);
        assert_eq!(parse_h264_sps_dimensions(&[0x67, 0x64]), None);
    }

    #[test]
    fn avcc_to_annexb_idr_detection_and_only_on_idr() {
        let mut cfg = AvcDecoderConfig::default();
        cfg.sps_list.push(vec![0x67, 0x64, 0x00, 0x28]);
        cfg.pps_list.push(vec![0x68, 0xEE, 0x3C, 0x80]);

        let p_slice = [0x00, 0x00, 0x00, 0x03, 0x41, 0x9A, 0x11];
        let mut out = Vec::new();
        let is_idr_p = convert_avcc_config_to_annexb_into(&p_slice, 4, Some(&cfg), true, &mut out);
        assert!(!is_idr_p);
        assert_eq!(out, vec![0x00, 0x00, 0x00, 0x01, 0x41, 0x9A, 0x11]);

        let idr_slice = [0x00, 0x00, 0x00, 0x03, 0x65, 0x88, 0x22];
        let is_idr_i =
            convert_avcc_config_to_annexb_into(&idr_slice, 4, Some(&cfg), true, &mut out);
        assert!(is_idr_i);
        assert_eq!(
            out,
            vec![
                0x00, 0x00, 0x00, 0x01, 0x67, 0x64, 0x00, 0x28, 0x00, 0x00, 0x00, 0x01, 0x68, 0xEE,
                0x3C, 0x80, 0x00, 0x00, 0x00, 0x01, 0x65, 0x88, 0x22
            ]
        );
    }

    #[test]
    fn sample_buffer_view_is_zero_copy_offset() {
        let payload = [0x00, 0x00, 0x00, 0x04, 0x65, 0xDE, 0xAD, 0xBE];
        let mut sdat = Vec::new();
        write_u32_le(&mut sdat, (8 + payload.len()) as u32);
        write_u32_le(&mut sdat, magic::SDAT);
        sdat.extend_from_slice(&payload);
        let mut sbuf = Vec::new();
        write_u32_le(&mut sbuf, (8 + sdat.len()) as u32);
        write_u32_le(&mut sbuf, magic::SBUF);
        sbuf.extend_from_slice(&sdat);

        let view = parse_sample_buffer_view(&sbuf).expect("valid sbuf");
        assert_eq!(view.sample_data_offset, 16);
        assert_eq!(view.sample_data_len, payload.len());
        assert_eq!(
            &sbuf[view.sample_data_offset..view.sample_data_offset + view.sample_data_len],
            &payload
        );
    }
}
