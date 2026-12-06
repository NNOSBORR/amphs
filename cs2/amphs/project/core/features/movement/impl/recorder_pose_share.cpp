#include <pch/pch.hpp>
#include "../recorder.hpp"
#include "../recorder_pose_share.hpp"
#include <external/lz4/lz4.h>
#include <cstring>
#include <fstream>

namespace features::movement::recorder::pose_share {
namespace {
constexpr std::size_t max_raw=32u*1024*1024;        // Decompressed skeleton bound.
constexpr std::size_t max_encoded=10u*1024*1024;     // Server MOVEMENT_POSE_MAX.
constexpr char magic[4]{'A','M','P','Z'};
constexpr char pose_magic[4]{'A','M','P','G'};       // recorder_ghost.cpp file header.
constexpr char alphabet[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string base64(const std::string& in) {
    std::string out;out.reserve((in.size()+2)/3*4);
    for(std::size_t i=0;i<in.size();i+=3) {
        const auto b0=static_cast<unsigned char>(in[i]);
        const auto b1=i+1<in.size()?static_cast<unsigned char>(in[i+1]):0u;
        const auto b2=i+2<in.size()?static_cast<unsigned char>(in[i+2]):0u;
        out+=alphabet[b0>>2];out+=alphabet[((b0&3)<<4)|(b1>>4)];
        out+=i+1<in.size()?alphabet[((b1&15)<<2)|(b2>>6)]:'=';
        out+=i+2<in.size()?alphabet[b2&63]:'=';
    }
    return out;
}
bool unbase64(const std::string& in,std::string& out) {
    if(in.empty()||in.size()%4)return false;
    const auto value=[](char c)->int{
        if(c>='A'&&c<='Z')return c-'A';if(c>='a'&&c<='z')return c-'a'+26;
        if(c>='0'&&c<='9')return c-'0'+52;if(c=='+')return 62;if(c=='/')return 63;return -1;};
    out.clear();out.reserve(in.size()/4*3);
    for(std::size_t i=0;i<in.size();i+=4) {
        int v[4];
        for(int k=0;k<4;++k) {
            const char c=in[i+k];
            // Padding only in the final quartet's last two places.
            if(c=='='){if(i+4!=in.size()||k<2||(k==2&&in[i+3]!='='))return false;v[k]=0;continue;}
            if((v[k]=value(c))<0)return false;
        }
        out+=static_cast<char>((v[0]<<2)|(v[1]>>4));
        if(in[i+2]!='=')out+=static_cast<char>(((v[1]&15)<<4)|(v[2]>>2));
        if(in[i+3]!='=')out+=static_cast<char>(((v[2]&3)<<6)|v[3]);
    }
    return true;
}
std::filesystem::path path_of(const std::string& id) {
    const auto dir=library_directory();return dir.empty()||!safe_id(id)?std::filesystem::path{}:dir/(id+".pose.bin");
}
}

std::string export_pose(const std::string& route_id) {
    const auto path=path_of(route_id);if(path.empty())return {};
    std::error_code ec;const auto size=std::filesystem::file_size(path,ec);
    if(ec||size<8||size>max_raw)return {};
    std::string raw(static_cast<std::size_t>(size),'\0');
    {std::ifstream in(path,std::ios::binary);if(!in||!in.read(raw.data(),static_cast<std::streamsize>(raw.size())))return {};}
    if(std::memcmp(raw.data(),pose_magic,4))return {};
    const int bound=LZ4_compressBound(static_cast<int>(raw.size()));if(bound<=0)return {};
    std::string packed(8+static_cast<std::size_t>(bound),'\0');
    std::memcpy(packed.data(),magic,4);
    const auto raw_size=static_cast<std::uint32_t>(raw.size());std::memcpy(packed.data()+4,&raw_size,4);
    const int written=LZ4_compress_default(raw.data(),packed.data()+8,static_cast<int>(raw.size()),bound);
    if(written<=0)return {};
    packed.resize(8+static_cast<std::size_t>(written));
    auto encoded=base64(packed);
    return encoded.size()<=max_encoded?encoded:std::string{};
}

bool import_pose(const std::string& route_id,const std::string& encoded) {
    const auto path=path_of(route_id);
    if(path.empty()||encoded.empty()||encoded.size()>max_encoded)return false;
    std::string packed;
    if(!unbase64(encoded,packed)||packed.size()<8||std::memcmp(packed.data(),magic,4))return false;
    std::uint32_t raw_size{};std::memcpy(&raw_size,packed.data()+4,4);
    if(raw_size<8||raw_size>max_raw)return false;
    std::string raw(raw_size,'\0');
    const int got=LZ4_decompress_safe(packed.data()+8,raw.data(),static_cast<int>(packed.size()-8),static_cast<int>(raw_size));
    // The ghost reader validates the full layout; here only the exact size and header.
    if(got!=static_cast<int>(raw_size)||std::memcmp(raw.data(),pose_magic,4))return false;
    std::error_code ec;std::filesystem::create_directories(path.parent_path(),ec);
    auto temp=path;temp+=".tmp";
    {std::ofstream out(temp,std::ios::binary|std::ios::trunc);if(!out||!out.write(raw.data(),static_cast<std::streamsize>(raw.size()))||!out.flush())return false;}
    return MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING)!=0;
}
}
