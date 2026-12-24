// Drives the GPU's H.264 decoder directly for MP4s in a simple form: progressive 4:2:0,
// short-term references, bounded reordering, one slice per picture. Anything else uses the lean path.
#include <dxva.h>

bool directActive = false;
UINT directWidth = 0, directHeight = 0;
double directRate = 60, directDuration = 0;
LONGLONG directFrameTime = 166667, directPts = 0, directTime = 0;
DXGI_COLOR_SPACE_TYPE directColorSpace = DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709;
bool directPending = false;

struct DirectBits {
  std::vector<BYTE> data;
  size_t at = 0;
  // Emulation-prevention bytes are removed so header fields read as plain bits.
  void load(const BYTE *nal, size_t size) {
    at = 0;
    data.clear();
    data.reserve(size);
    for (size_t i = 0; i < size; i++) {
      if (i >= 2 && nal[i] == 3 && !nal[i - 1] && !nal[i - 2])
        continue;
      data.push_back(nal[i]);
    }
  }
  unsigned bit() {
    if (at >= data.size() * 8)
      throw E_INVALIDARG;
    unsigned v = (data[at >> 3] >> (7 - (at & 7))) & 1;
    ++at;
    return v;
  }
  unsigned u(int n) {
    unsigned v = 0;
    while (n--)
      v = v << 1 | bit();
    return v;
  }
  unsigned ue() {
    int zeros = 0;
    while (!bit())
      if (++zeros > 31)
        throw E_INVALIDARG;
    return (1u << zeros) - 1 + u(zeros);
  }
  int se() {
    unsigned k = ue();
    return k & 1 ? int((k + 1) / 2) : -int(k / 2);
  }
  bool more() {
    size_t last = data.size() * 8;
    while (last && !((data[(last - 1) >> 3] >> (7 - ((last - 1) & 7))) & 1))
      --last;
    return at + 1 < last;
  }
};
struct DirectSps {
  unsigned id = 0;
  unsigned level = 0, log2FrameNum = 4, pocType = 0, log2PocLsb = 4, refs = 0, widthMbs = 0, heightMbs = 0;
  unsigned direct8x8 = 0, cropRight = 0, cropBottom = 0, matrix = 2, fullRange = 0;
};
struct DirectPps {
  unsigned id = 0, spsId = 0;
  unsigned cabac = 0, bottomPoc = 0, refL0 = 0, refL1 = 0, weightedBi = 0, deblockControl = 0, constrainedIntra = 0;
  unsigned redundant = 0, transform8x8 = 0, weighted = 0;
  int qp = 0, qs = 0, chromaOffset = 0, chromaOffset2 = 0;
};
struct DirectSample {
  ULONGLONG offset;
  UINT size;
  bool sync;
  int8_t shift = 0;
};
constexpr unsigned MaxDirectRefs = 5;
constexpr unsigned MaxSurfaces = MaxDirectRefs + 2;
struct DirectState {
  DirectSps sps;
  DirectPps pps;
  std::vector<DirectSample> samples;
  std::vector<BYTE> packet;
  DirectBits sliceHeader;
  HANDLE file = INVALID_HANDLE_VALUE;
  unsigned lengthBytes = 4;
  ComPtr<ID3D11VideoDevice> videoDevice;
  ComPtr<ID3D11VideoContext> videoContext;
  ComPtr<ID3D11VideoDecoder> decoder;
  ComPtr<ID3D11Texture2D> surfaces;
  ComPtr<ID3D11VideoDecoderOutputView> views[MaxSurfaces];
  bool reordered = false;
  unsigned surfaceCount = 0, display = 0, key = 0, firstOffset = 0;
  unsigned queued[MaxSurfaces]{}; // One-based display index, or zero if the frame has been presented.
  size_t next = 0;
  UINT decoded = 0, shown = 0, feedback = 0, delta = 1, timescale = 1;
  bool hasShown = false, started = false;
  struct Reference { UINT surface, frameNum; int poc; } refs[MaxDirectRefs]{};
  unsigned refCount = 0, frameNumOffset = 0, previousFrameNum = 0;
  int pocMsb = 0, previousPocLsb = 0;
};
std::unique_ptr<DirectState> direct;
// Test hook: LITELY_TEST_DIRECT_FAIL=N makes the Nth decode fail.
unsigned directFailAfter = [] {
  wchar_t value[16]{};
  return GetEnvironmentVariableW(L"LITELY_TEST_DIRECT_FAIL", value, 16) ? unsigned(_wtoi(value)) : 0u;
}();

void directSps(const BYTE *nal, size_t size, DirectSps &s) {
  if (size < 4 || (nal[0] & 31) != 7)
    throw E_NOTIMPL;
  DirectBits b;
  b.load(nal + 1, size - 1);
  unsigned profile = b.u(8);
  b.u(8);
  s.level = b.u(8);
  s.id = b.ue();
  if (s.id > 31)
    throw E_INVALIDARG;
  if (profile != 66 && profile != 77 && profile != 88 && profile != 100)
    throw E_NOTIMPL;
  if (profile == 100 && (b.ue() != 1 || b.ue() || b.ue() || b.bit() || b.bit()))
    throw E_NOTIMPL;
  unsigned frameBits = b.ue(), pocBits = 0;
  s.pocType = b.ue();
  if (s.pocType == 0)
    pocBits = b.ue();
  else if (s.pocType != 2)
    throw E_NOTIMPL;
  s.refs = b.ue();
  if (frameBits > 12 || pocBits > 12 || !s.refs || s.refs > MaxDirectRefs || b.bit())
    throw E_NOTIMPL;
  s.log2FrameNum = frameBits + 4;
  s.log2PocLsb = pocBits + 4;
  s.widthMbs = b.ue() + 1;
  s.heightMbs = b.ue() + 1;
  if (!s.widthMbs || !s.heightMbs || s.widthMbs > 512 || s.heightMbs > 512 || !b.bit())
    throw E_NOTIMPL;
  s.direct8x8 = b.bit();
  if (b.bit()) {
    unsigned left = b.ue(), right = b.ue(), top = b.ue(), bottom = b.ue();
    if (left || top || right > 7 || bottom > 7)
      throw E_NOTIMPL;
    s.cropRight = right * 2;
    s.cropBottom = bottom * 2;
  }
  if (b.bit()) {
    if (b.bit() && b.u(8) == 255)
      b.u(32);
    if (b.bit())
      b.bit();
    if (b.bit()) {
      b.u(3);
      s.fullRange = b.bit();
      if (b.bit()) {
        b.u(16);
        s.matrix = b.u(8);
      }
    }
  }
}
void directPps(const BYTE *nal, size_t size, DirectPps &p) {
  if (size < 2 || (nal[0] & 31) != 8)
    throw E_NOTIMPL;
  DirectBits b;
  b.load(nal + 1, size - 1);
  p.id = b.ue();
  p.spsId = b.ue();
  if (p.id > 255)
    throw E_INVALIDARG;
  p.cabac = b.bit();
  p.bottomPoc = b.bit();
  if (b.ue())
    throw E_NOTIMPL;
  p.refL0 = b.ue();
  p.refL1 = b.ue();
  p.weighted = b.bit();
  p.weightedBi = b.u(2);
  if (p.bottomPoc || p.refL0 > 31 || p.refL1 > 31)
    throw E_NOTIMPL;
  p.qp = b.se();
  p.qs = b.se();
  p.chromaOffset = p.chromaOffset2 = b.se();
  if (p.qp < -26 || p.qp > 25 || p.qs < -26 || p.qs > 25 || p.chromaOffset < -12 || p.chromaOffset > 12)
    throw E_NOTIMPL;
  p.deblockControl = b.bit();
  p.constrainedIntra = b.bit();
  p.redundant = b.bit();
  if (b.more()) {
    p.transform8x8 = b.bit();
    if (b.bit())
      throw E_NOTIMPL;
    p.chromaOffset2 = b.se();
    if (p.chromaOffset2 < -12 || p.chromaOffset2 > 12)
      throw E_NOTIMPL;
  }
}
// A bounds-checked view of MP4 box contents; numbers are big-endian.
struct DirectBox {
  const BYTE *bytes = nullptr;
  size_t length = 0;
  const BYTE *need(size_t at, size_t count) const {
    if (at > length || count > length - at)
      throw E_INVALIDARG;
    return bytes + at;
  }
  UINT u32(size_t at) const {
    auto p = need(at, 4);
    return UINT(p[0]) << 24 | UINT(p[1]) << 16 | UINT(p[2]) << 8 | p[3];
  }
  ULONGLONG u64(size_t at) const { return ULONGLONG(u32(at)) << 32 | u32(at + 4); }
  UINT u16(size_t at) const {
    auto p = need(at, 2);
    return UINT(p[0]) << 8 | p[1];
  }
  DirectBox from(size_t at) const { return {need(at, 0), length - at}; }
  // The contents of the first child box of this type, or an empty view.
  DirectBox child(const char *type) const {
    for (size_t at = 0; at + 8 <= length;) {
      ULONGLONG size = u32(at);
      size_t header = 8;
      if (size == 1) {
        size = u64(at + 8);
        header = 16;
      } else if (!size)
        size = length - at;
      if (size < header || size > length - at)
        throw E_INVALIDARG;
      if (!memcmp(need(at + 4, 4), type, 4))
        return {bytes + at + header, size_t(size) - header};
      at += size_t(size);
    }
    return {};
  }
};
void directSend(DirectState &d, D3D11_VIDEO_DECODER_BUFFER_TYPE type, const void *data, UINT bytes,
                D3D11_VIDEO_DECODER_BUFFER_DESC &desc) {
  UINT capacity = 0;
  void *target = nullptr;
  check(d.videoContext->GetDecoderBuffer(d.decoder.Get(), type, &capacity, &target));
  // Write the start code and padding directly into the driver's buffer.
  const bool slice = type == D3D11_VIDEO_DECODER_BUFFER_BITSTREAM;
  const UINT required = slice ? (3 + bytes + 127) / 128 * 128 : bytes;
  if (required <= capacity) {
    if (slice) {
      auto out = static_cast<BYTE *>(target);
      out[0] = out[1] = 0;
      out[2] = 1;
      memcpy(out + 3, data, bytes);
      memset(out + 3 + bytes, 0, required - 3 - bytes);
    } else
      memcpy(target, data, bytes);
  }
  check(d.videoContext->ReleaseDecoderBuffer(d.decoder.Get(), type));
  if (required > capacity)
    throw E_OUTOFMEMORY;
  desc = {};
  desc.BufferType = type;
  desc.DataSize = required;
}
// The GPU handles list ordering and weights. Return the short-term slots retired by this picture.
unsigned checkDirectReferences(DirectBits &b, const DirectState &d, unsigned frameNum, bool idr, unsigned type, bool ref) {
  if (d.pps.redundant)
    throw E_NOTIMPL;
  if (type != 2) {
    if (type == 1)
      b.bit(); // direct_spatial_mv_pred_flag
    bool overrideCount = b.bit() != 0;
    unsigned last = overrideCount ? b.ue() : d.pps.refL0;
    unsigned last1 = type == 1 && overrideCount ? b.ue() : d.pps.refL1;
    if (last > 31)
      throw E_NOTIMPL;
    unsigned changes = 0;
    if (b.bit()) {
      // Weighted prediction can list the same short-term frame more than once.
      unsigned number = frameNum, range = 1u << d.sps.log2FrameNum;
      for (unsigned op = b.ue(); op != 3; op = b.ue()) {
        if (op > 1 || changes > last)
          throw E_NOTIMPL;
        ++changes;
        unsigned delta = b.ue();
        if (delta >= range)
          throw E_INVALIDARG;
        number = (number + (op ? delta + 1 : range - delta - 1)) % range;
        if (std::none_of(d.refs, d.refs + d.refCount, [number](const auto &r) { return r.frameNum == number; }))
          throw E_NOTIMPL;
      }
    }
    if (last >= d.refCount && changes <= last)
      throw E_NOTIMPL;
    if (type == 1 && (last1 >= d.refCount || b.bit() || d.pps.weightedBi > 2 || d.pps.weightedBi == 1))
      throw E_NOTIMPL;
    if (type == 0 && d.pps.weighted) {
      if (b.ue() > 7 || b.ue() > 7)
        throw E_NOTIMPL;
      for (unsigned i = 0; i <= last; ++i) {
        if (b.bit()) {
          b.se();
          b.se();
        }
        if (b.bit())
          for (int j = 0; j < 4; ++j)
            b.se();
      }
    }
  }
  if (!ref)
    return 0;
  if (idr)
    b.bit(); // no_output_of_prior_pics_flag
  if (!b.bit())
    return d.refCount == d.sps.refs ? 1u : 0;
  if (idr || !d.reordered)
    throw E_NOTIMPL;
  unsigned retired = 0, range = 1u << d.sps.log2FrameNum;
  for (unsigned op = b.ue(); op; op = b.ue()) {
    if (op != 1)
      throw E_NOTIMPL;
    unsigned diff = b.ue();
    if (diff >= range)
      throw E_INVALIDARG;
    auto number = (frameNum + range - diff - 1) % range;
    unsigned i = 0;
    while (i < d.refCount && d.refs[i].frameNum != number)
      ++i;
    if (i == d.refCount || (retired & (1u << i)))
      throw E_NOTIMPL;
    retired |= 1u << i;
  }
  if (!retired && d.refCount == d.sps.refs)
    throw E_INVALIDARG;
  return retired;
}
void decodePicture(DirectState &d) {
  if (directFailAfter && !--directFailAfter)
    throw E_FAIL;
  const size_t index = d.next;
  const DirectSample &sample = d.samples[index];
  OVERLAPPED where{};
  where.Offset = DWORD(sample.offset);
  where.OffsetHigh = DWORD(sample.offset >> 32);
  DWORD got = 0;
  if (!ReadFile(d.file, d.packet.data(), sample.size, &got, &where) || got != sample.size)
    throw HRESULT_FROM_WIN32(ERROR_READ_FAULT);
  const BYTE *nal = nullptr;
  size_t nalSize = 0;
  const bool checkReferences = d.reordered || d.sps.refs > 1 || d.pps.weighted;
  for (size_t at = 0; at + d.lengthBytes <= sample.size;) {
    size_t length = 0;
    for (unsigned i = 0; i < d.lengthBytes; i++)
      length = length << 8 | d.packet[at + i];
    at += d.lengthBytes;
    if (!length || length > sample.size - at)
      throw E_INVALIDARG;
    int type = d.packet[at] & 31;
    if (checkReferences && (type == 7 || type == 8)) // The reference pool assumes fixed parameter sets.
      throw E_NOTIMPL;
    if (type == 1 || type == 5) {
      if (nal)
        throw E_NOTIMPL;
      nal = &d.packet[at];
      nalSize = length;
    }
    at += length;
  }
  if (!nal || nalSize < 2)
    throw E_INVALIDARG;
  const bool isRef = (nal[0] & 0x60) != 0;
  const bool idr = (nal[0] & 31) == 5;
  auto &b = d.sliceHeader;
  b.load(nal + 1, std::min<size_t>(nalSize - 1, 64));
  if (b.ue())
    throw E_NOTIMPL;
  unsigned sliceType = b.ue();
  if (sliceType > 9 || b.ue() != d.pps.id)
    throw E_NOTIMPL;
  sliceType %= 5;
  unsigned frameNum = b.u(d.sps.log2FrameNum);
  if (sliceType > 2 || (!d.reordered && sliceType == 1) || (!isRef && sliceType != 1))
    throw E_NOTIMPL;
  if (idr) {
    b.ue();
    d.pocMsb = d.previousPocLsb = 0;
    d.frameNumOffset = 0;
    d.refCount = 0;
    d.key = UINT(index);
  }
  int poc = 0;
  if (d.sps.pocType == 0) {
    int lsb = int(b.u(d.sps.log2PocLsb)), range = 1 << d.sps.log2PocLsb;
    int msb = d.pocMsb;
    if (lsb < d.previousPocLsb && d.previousPocLsb - lsb >= range / 2)
      msb += range;
    else if (lsb > d.previousPocLsb && lsb - d.previousPocLsb > range / 2)
      msb -= range;
    if (isRef) {
      d.pocMsb = msb;
      d.previousPocLsb = lsb;
    }
    poc = msb + lsb;
    if (d.reordered && poc != 2 * (int(index) + sample.shift - int(d.key)))
      throw E_NOTIMPL;
  } else {
    if (!idr && frameNum < d.previousFrameNum)
      d.frameNumOffset += 1u << d.sps.log2FrameNum;
    poc = idr ? 0 : int(2 * (d.frameNumOffset + frameNum));
  }
  unsigned retired = d.refCount ? 1 : 0;
  if (checkReferences) {
    if (idr != sample.sync || (idr && (sliceType != 2 || frameNum)) ||
        (!idr && frameNum != (d.previousFrameNum + 1) % (1u << d.sps.log2FrameNum)))
      throw E_NOTIMPL;
    retired = checkDirectReferences(b, d, frameNum, idr, sliceType, isRef);
  }
  if (isRef)
    d.previousFrameNum = frameNum;
  if (!d.refCount && sliceType != 2)
    throw E_INVALIDARG;
  // A B-frame can still be waiting to be shown after it stops being a reference.
  UINT target = 0;
  while (target < d.surfaceCount && (d.queued[target] || (d.hasShown && target == d.shown) ||
         std::any_of(d.refs, d.refs + d.refCount, [target](auto &r) { return r.surface == target; })))
    ++target;
  if (target == d.surfaceCount)
    throw E_NOTIMPL;
  DXVA_PicParams_H264 pp{};
  pp.wFrameWidthInMbsMinus1 = USHORT(d.sps.widthMbs - 1);
  pp.wFrameHeightInMbsMinus1 = USHORT(d.sps.heightMbs - 1);
  pp.CurrPic.Index7Bits = target;
  pp.num_ref_frames = UCHAR(d.sps.refs);
  pp.chroma_format_idc = 1;
  pp.RefPicFlag = isRef;
  pp.constrained_intra_pred_flag = d.pps.constrainedIntra;
  pp.weighted_pred_flag = d.pps.weighted;
  pp.weighted_bipred_idc = d.pps.weightedBi;
  pp.MbsConsecutiveFlag = 1;
  pp.frame_mbs_only_flag = 1;
  pp.transform_8x8_mode_flag = d.pps.transform8x8;
  pp.MinLumaBipredSize8x8Flag = d.sps.level >= 31;
  pp.IntraPicFlag = sliceType == 2;
  pp.Reserved16Bits = 3;
  if (!++d.feedback)
    ++d.feedback;
  pp.StatusReportFeedbackNumber = d.feedback;
  for (auto &entry : pp.RefFrameList)
    entry.bPicEntry = 0xff;
  for (unsigned i = 0; i < d.refCount; ++i) {
    const auto &ref = d.refs[i];
    pp.RefFrameList[i].bPicEntry = UCHAR(ref.surface);
    pp.FieldOrderCntList[i][0] = pp.FieldOrderCntList[i][1] = ref.poc;
    pp.FrameNumList[i] = USHORT(ref.frameNum);
    pp.UsedForReferenceFlags |= 3u << (2 * i);
  }
  pp.CurrFieldOrderCnt[0] = pp.CurrFieldOrderCnt[1] = poc;
  pp.pic_init_qs_minus26 = CHAR(d.pps.qs);
  pp.chroma_qp_index_offset = CHAR(d.pps.chromaOffset);
  pp.second_chroma_qp_index_offset = CHAR(d.pps.chromaOffset2);
  pp.ContinuationFlag = 1;
  pp.pic_init_qp_minus26 = CHAR(d.pps.qp);
  pp.num_ref_idx_l0_active_minus1 = UCHAR(d.pps.refL0);
  pp.num_ref_idx_l1_active_minus1 = UCHAR(d.pps.refL1);
  pp.frame_num = USHORT(frameNum);
  pp.log2_max_frame_num_minus4 = UCHAR(d.sps.log2FrameNum - 4);
  pp.pic_order_cnt_type = UCHAR(d.sps.pocType);
  pp.log2_max_pic_order_cnt_lsb_minus4 = UCHAR(d.sps.pocType == 0 ? d.sps.log2PocLsb - 4 : 0);
  pp.direct_8x8_inference_flag = UCHAR(d.sps.direct8x8);
  pp.entropy_coding_mode_flag = UCHAR(d.pps.cabac);
  pp.pic_order_present_flag = UCHAR(d.pps.bottomPoc);
  pp.deblocking_filter_control_present_flag = UCHAR(d.pps.deblockControl);
  pp.redundant_pic_cnt_present_flag = UCHAR(d.pps.redundant);
  DXVA_Qmatrix_H264 flat;
  memset(&flat, 16, sizeof flat);
  DXVA_Slice_H264_Short slice{};
  slice.SliceBytesInBuffer = 3 + UINT(nalSize);
  HRESULT begun = E_PENDING;
  for (int attempt = 0; attempt < 50; attempt++) {
    begun = d.videoContext->DecoderBeginFrame(d.decoder.Get(), d.views[target].Get(), 0, nullptr);
    if (begun != E_PENDING && begun != HRESULT(0x8876021C))
      break;
    Sleep(2);
  }
  check(begun);
  HRESULT sent = S_OK;
  try {
    D3D11_VIDEO_DECODER_BUFFER_DESC buffers[4];
    directSend(d, D3D11_VIDEO_DECODER_BUFFER_PICTURE_PARAMETERS, &pp, sizeof pp, buffers[0]);
    directSend(d, D3D11_VIDEO_DECODER_BUFFER_INVERSE_QUANTIZATION_MATRIX, &flat, sizeof flat, buffers[1]);
    directSend(d, D3D11_VIDEO_DECODER_BUFFER_BITSTREAM, nal, UINT(nalSize), buffers[2]);
    directSend(d, D3D11_VIDEO_DECODER_BUFFER_SLICE_CONTROL, &slice, sizeof slice, buffers[3]);
    buffers[2].NumMBsInBuffer = buffers[3].NumMBsInBuffer = d.sps.widthMbs * d.sps.heightMbs;
    sent = d.videoContext->SubmitDecoderBuffers(d.decoder.Get(), 4, buffers);
  } catch (HRESULT error) {
    sent = error;
  }
  HRESULT ended = d.videoContext->DecoderEndFrame(d.decoder.Get());
  check(sent);
  check(ended);
  if (isRef) {
    unsigned keep = 0;
    for (unsigned i = 0; i < d.refCount; ++i)
      if (!(retired & (1u << i)))
        d.refs[keep++] = d.refs[i];
    if (keep >= d.sps.refs)
      throw E_NOTIMPL;
    d.refs[keep] = {target, frameNum, poc};
    d.refCount = keep + 1;
  }
  d.queued[target] = UINT(int(index) + sample.shift + 1);
  ++d.next;
}
void directDecode() {
  DirectState &d = *direct;
  directPending = false;
  const UINT index = d.display;
  for (;;) {
    auto slot = std::find(d.queued, d.queued + d.surfaceCount, index + 1);
    if (slot != d.queued + d.surfaceCount) {
      d.decoded = UINT(slot - d.queued);
      *slot = 0;
      break;
    }
    if (d.next >= d.samples.size())
      throw E_INVALIDARG;
    decodePicture(d);
  }
  if (++d.display == d.samples.size()) {
    d.display = 0;
    d.next = 0;
  }
  const LONGLONG pts = LONGLONG((double(index) * d.delta + d.firstOffset) * 1e7 / d.timescale + 0.5);
  if (d.started)
    directTime += index ? pts - directPts : directFrameTime;
  d.started = true;
  directPts = pts;
  directPending = true;
}
ID3D11Texture2D *directTexture() { return direct->surfaces.Get(); }
UINT directPendingIndex() { return direct->decoded; }
// The last frame handed to the screen, or the first decoded one before any was shown.
UINT directStillIndex() { return direct->hasShown ? direct->shown : direct->decoded; }
void directShow() {
  direct->shown = direct->decoded;
  direct->hasShown = true;
  directPending = false;
}
void directClose() {
  if (direct && direct->file != INVALID_HANDLE_VALUE)
    CloseHandle(direct->file);
  direct.reset();
  directActive = directPending = false;
}
// False when the file is outside the simple form or this GPU cannot decode it this way.
bool directOpen(const fs::path &path, double start) {
  directClose();
  try {
    direct = std::make_unique<DirectState>();
    DirectState &d = *direct;
    d.file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                         FILE_FLAG_RANDOM_ACCESS, nullptr);
    if (d.file == INVALID_HANDLE_VALUE)
      throw E_NOTIMPL;
    LARGE_INTEGER fileSize{};
    check(GetFileSizeEx(d.file, &fileSize) ? S_OK : E_FAIL);
    std::vector<BYTE> index;
    int boxes = 0;
    for (ULONGLONG at = 0; at + 8 <= ULONGLONG(fileSize.QuadPart);) {
      if (++boxes > 1024)
        throw E_NOTIMPL;
      BYTE header[16]{};
      OVERLAPPED where{};
      where.Offset = DWORD(at);
      where.OffsetHigh = DWORD(at >> 32);
      DWORD got = 0;
      if (!ReadFile(d.file, header, 16, &got, &where) || got < 8)
        throw E_INVALIDARG;
      DirectBox top{header, got};
      ULONGLONG size = top.u32(0), skip = 8;
      if (size == 1) {
        size = top.u64(8);
        skip = 16;
      } else if (!size)
        size = ULONGLONG(fileSize.QuadPart) - at;
      if (size < skip || size > ULONGLONG(fileSize.QuadPart) - at)
        throw E_INVALIDARG;
      if (!memcmp(header + 4, "moov", 4)) {
        if (size - skip > 64u << 20)
          throw E_NOTIMPL;
        index.resize(size_t(size - skip));
        where.Offset = DWORD(at + skip);
        where.OffsetHigh = DWORD((at + skip) >> 32);
        if (!ReadFile(d.file, index.data(), DWORD(index.size()), &got, &where) || got != index.size())
          throw E_INVALIDARG;
        break;
      }
      at += size;
    }
    DirectBox movie{index.data(), index.size()}, table;
    UINT timescale = 0;
    for (size_t at = 0; at + 8 <= movie.length && !table.bytes;) {
      UINT size = movie.u32(at);
      if (size < 8 || size > movie.length - at)
        throw E_INVALIDARG;
      if (!memcmp(movie.need(at + 4, 4), "trak", 4)) {
        DirectBox media = DirectBox{movie.bytes + at + 8, size - 8}.child("mdia");
        DirectBox handler = media.child("hdlr"), header = media.child("mdhd");
        if (handler.bytes && header.bytes && !memcmp(handler.need(8, 4), "vide", 4)) {
          timescale = header.u32(header.need(0, 1)[0] == 1 ? 20 : 12);
          table = media.child("minf").child("stbl");
        }
      }
      at += size;
    }
    if (!table.bytes || !timescale || movie.child("mvex").bytes)
      throw E_NOTIMPL;
    DirectBox description = table.child("stsd");
    if (description.u32(4) != 1 || memcmp(description.need(12, 4), "avc1", 4))
      throw E_NOTIMPL;
    DirectBox setup = description.from(16 + 78).child("avcC");
    d.lengthBytes = (setup.need(4, 1)[0] & 3) + 1;
    if ((setup.need(5, 1)[0] & 31) != 1)
      throw E_NOTIMPL;
    UINT spsSize = setup.u16(6);
    directSps(setup.need(8, spsSize), spsSize, d.sps);
    if (setup.need(8 + spsSize, 1)[0] != 1)
      throw E_NOTIMPL;
    UINT ppsSize = setup.u16(9 + spsSize);
    directPps(setup.need(11 + spsSize, ppsSize), ppsSize, d.pps);
    if (d.pps.spsId != d.sps.id)
      throw E_NOTIMPL;
    DirectBox times = table.child("stts"), sizes = table.child("stsz"), chunks = table.child("stsc");
    DirectBox offsets32 = table.child("stco"), offsets64 = table.child("co64"), syncs = table.child("stss");
    if (!times.u32(4))
      throw E_NOTIMPL;
    UINT delta = times.u32(12);
    for (UINT i = 1; i < times.u32(4); i++)
      if (times.u32(8 + 8 * i + 4) != delta)
        throw E_NOTIMPL;
    UINT fixedSize = sizes.u32(4), count = sizes.u32(8);
    UINT chunkCount = (offsets32.bytes ? offsets32 : offsets64).u32(4), runs = chunks.u32(4);
    if (!delta || !count || count > 1u << 22 || !chunkCount || !runs || timescale / delta < 1 || timescale / delta > 240)
      throw E_NOTIMPL;
    d.delta = delta;
    d.timescale = timescale;
    d.samples.reserve(count);
    UINT run = 0, maxPacket = 0;
    for (UINT chunk = 1; chunk <= chunkCount && d.samples.size() < count; chunk++) {
      while (run + 1 < runs && chunks.u32(8 + 12 * (run + 1)) <= chunk)
        ++run;
      ULONGLONG at = offsets32.bytes ? offsets32.u32(8 + 4 * (chunk - 1)) : offsets64.u64(8 + 8 * (chunk - 1));
      for (UINT i = chunks.u32(8 + 12 * run + 4); i && d.samples.size() < count; i--) {
        UINT size = fixedSize ? fixedSize : sizes.u32(12 + 4 * UINT(d.samples.size()));
        if (size > 16u << 20 || at > ULONGLONG(fileSize.QuadPart) || size > ULONGLONG(fileSize.QuadPart) - at)
          throw E_INVALIDARG;
        d.samples.push_back({at, size, !syncs.bytes});
        maxPacket = std::max(maxPacket, size);
        at += size;
      }
    }
    if (d.samples.size() != count)
      throw E_INVALIDARG;
    for (UINT i = 0; syncs.bytes && i < syncs.u32(4); i++) {
      UINT number = syncs.u32(8 + 4 * i);
      if (number && number <= count)
        d.samples[number - 1].sync = true;
    }
    if (!d.samples[0].sync)
      throw E_NOTIMPL;
    // Starting at zero needs no pre-roll. Keep the tighter limit for seeks on the UI thread.
    const size_t maxGap = start > 0 ? 120 : 250;
    for (size_t i = 0, gap = 0; i < d.samples.size(); i++)
      if (d.samples[i].sync)
        gap = 0;
      else if (++gap >= maxGap)
        throw E_NOTIMPL;
    auto composition = table.child("ctts");
    d.reordered = composition.bytes != nullptr;
    if (d.reordered) {
      if (composition.u32(0) || d.sps.pocType != 0 || !composition.u32(4))
        throw E_NOTIMPL;
      // Match the source reader's timestamps, including its initial composition offset.
      d.firstOffset = composition.u32(12);
      if (d.firstOffset % delta || d.firstOffset / delta > 4)
        throw E_NOTIMPL;
      // Accept only a permutation of constant-rate frames within each keyframe interval.
      std::vector<bool> used(count);
      UINT at = 0;
      LONGLONG lastKey = 0;
      for (UINT i = 0; i < composition.u32(4); ++i) {
        UINT n = composition.u32(8 + size_t(i) * 8);
        auto offset = LONGLONG(composition.u32(12 + size_t(i) * 8)) - d.firstOffset;
        auto shift = offset / delta;
        if (!n || n > count - at || shift < -2 || shift > 8 || offset % delta)
          throw E_NOTIMPL;
        for (; n; --n, ++at) {
          auto shown = at + shift;
          if (d.samples[at].sync)
            lastKey = at;
          if (shown < lastKey || shown >= count || used[size_t(shown)] || (d.samples[at].sync && shift))
            throw E_NOTIMPL;
          used[size_t(shown)] = true;
          d.samples[at].shift = int8_t(shift);
        }
      }
      if (at != count)
        throw E_INVALIDARG;
    }
    // The MP4 box views are finished. Release the index before allocating decoder buffers.
    std::vector<BYTE>().swap(index);
    // ReadFile overwrites each packet. Resizing per frame would zero bytes again on every increase.
    d.packet.resize(maxPacket);
    directWidth = d.sps.widthMbs * 16 - d.sps.cropRight;
    directHeight = d.sps.heightMbs * 16 - d.sps.cropBottom;
    directRate = double(timescale) / delta;
    directFrameTime = LONGLONG(1e7 * delta / timescale + 0.5);
    directDuration = double(count) * delta / timescale;
    bool bt601 = d.sps.matrix == 5 || d.sps.matrix == 6 || (d.sps.matrix != 1 && directHeight < 720);
    directColorSpace = bt601 ? (d.sps.fullRange ? DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P601
                                                : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P601)
                             : (d.sps.fullRange ? DXGI_COLOR_SPACE_YCBCR_FULL_G22_LEFT_P709
                                                : DXGI_COLOR_SPACE_YCBCR_STUDIO_G22_LEFT_P709);
    check(device.As(&d.videoDevice));
    check(context.As(&d.videoContext));
    D3D11_VIDEO_DECODER_DESC desc{D3D11_DECODER_PROFILE_H264_VLD_NOFGT, d.sps.widthMbs * 16, d.sps.heightMbs * 16,
                                  DXGI_FORMAT_NV12};
    UINT configs = 0;
    check(d.videoDevice->GetVideoDecoderConfigCount(&desc, &configs));
    D3D11_VIDEO_DECODER_CONFIG config{};
    bool found = false;
    for (UINT i = 0; i < configs && !found; i++) {
      check(d.videoDevice->GetVideoDecoderConfig(&desc, i, &config));
      found = config.ConfigBitstreamRaw == 2;
    }
    if (!found)
      throw E_NOTIMPL;
    check(d.videoDevice->CreateVideoDecoder(&desc, &config, &d.decoder));
    D3D11_TEXTURE2D_DESC td{};
    td.Width = desc.SampleWidth;
    td.Height = desc.SampleHeight;
    td.MipLevels = 1;
    td.ArraySize = d.surfaceCount = d.sps.refs + (d.reordered ? 2 : 1);
    td.Format = DXGI_FORMAT_NV12;
    td.SampleDesc.Count = 1;
    td.BindFlags = D3D11_BIND_DECODER;
    check(device->CreateTexture2D(&td, nullptr, &d.surfaces));
    for (UINT i = 0; i < td.ArraySize; i++) {
      D3D11_VIDEO_DECODER_OUTPUT_VIEW_DESC view{};
      view.DecodeProfile = D3D11_DECODER_PROFILE_H264_VLD_NOFGT;
      view.ViewDimension = D3D11_VDOV_DIMENSION_TEXTURE2D;
      view.Texture2D.ArraySlice = i;
      check(d.videoDevice->CreateVideoDecoderOutputView(d.surfaces.Get(), &view, &d.views[i]));
    }
    // Start at the first frame at or after the saved position, decoding forward from its key frame.
    double first = std::ceil((start * timescale - d.firstOffset) / delta - 0.001);
    size_t wanted = first > 0 && first < count ? size_t(first) : 0;
    size_t key = wanted;
    while (!d.samples[key].sync)
      --key;
    d.next = key;
    for (d.display = UINT(key); d.display <= wanted && d.display >= key;) {
      directDecode();
      if (d.display == 0)
        break;
    }
    directTime = directPts;
    directActive = true;
    return true;
  } catch (...) {
    directClose();
    return false;
  }
}
