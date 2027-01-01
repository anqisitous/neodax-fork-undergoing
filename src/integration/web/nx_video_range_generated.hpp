// generated from nx_spec "video_range" (family: video)
// current video byte range: offset u64le, length u64le, flags u8
struct NxVideoRange {
    uint64_t offset = 0;
    uint64_t length = 0;
    uint8_t flags = 0;
    std::vector<uint8_t> payload;   // trailing bytes

    bool parse(const uint8_t* data, size_t size, size_t* consumed = nullptr) {
        if (0 + 8 > size) return false;
        { uint64_t v=0,u=0; for(int i=0;i<8;++i)v=(v<<8)|data[0+i];for(int i=0;i<8;++i)u|=(uint64_t)data[0+i]<<(8*i); offset=(uint64_t)(u); }
        if (8 + 8 > size) return false;
        { uint64_t v=0,u=0; for(int i=0;i<8;++i)v=(v<<8)|data[8+i];for(int i=0;i<8;++i)u|=(uint64_t)data[8+i]<<(8*i); length=(uint64_t)(u); }
        if (16 + 1 > size) return false;
        flags = (uint8_t)(((uint64_t)data[16] >> 0) & 0x1ULL);
        if (size > 17) payload.assign(data + 17, data + size);
        if (consumed) *consumed = size;
        return true;
    }

    std::vector<uint8_t> serialize() const {
        std::vector<uint8_t> out(17, 0);
        { uint64_t v=(uint64_t)offset; for(int i=0;i<8;++i) out[0+i]=(uint8_t)((v>>(8*i))&0xff); }
        { uint64_t v=(uint64_t)length; for(int i=0;i<8;++i) out[8+i]=(uint8_t)((v>>(8*i))&0xff); }
        out[16] |= (uint8_t)(((uint64_t)flags & 0x1ULL) << 0);
        out.insert(out.end(), payload.begin(), payload.end());
        return out;
    }

    static const char* spec_name() { return "video_range"; }
};

