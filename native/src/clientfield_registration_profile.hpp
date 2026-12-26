#pragma once
#include <array>
#include <cstdint>
#include <string_view>

namespace clientfield_registration_profile {
struct Range {uint32_t rva, size;std::string_view sha256;};
struct Profile {std::string_view game;std::array<Range,7> ranges;};
inline constexpr std::array profiles{
    Profile{"9ba98dba41e18ef47de6c63937340f8eae7cb251f8fbc2e78d70047b64aa15b5",{{
        Range{0x135d50,0x441,"b854c5bb09e4d822d0080e8820e40dff597202baf30bf1f3a2a7da50d4964454"},
        Range{0x133ad0,0x1c4,"87bcd27265a995cc24f247e73aa8ee7d775bdbab7c108465a014da32210d15eb"},
        Range{0x1a63bf0,0xf3,"f0818e15b0df04db7ab551297e66ab54e530e54a4ce37cecdc6daec6de60b785"},
        Range{0x19c3800,0x3,"01cb47d078b4841b8408ec4fe278efa83115c6f6e101972987507d2b2b57dcf0"},
        Range{0x19c3810,0x3,"e18aacce29affcdddaa5f641ac1ec12552e0fe9d066e6408941b1792818b8619"},
        Range{0x19c3820,0x3,"e18aacce29affcdddaa5f641ac1ec12552e0fe9d066e6408941b1792818b8619"},
        Range{0x19d19a5,0x2a,"ada37c92bc7c72b6159dd996aaa13738623f375dff1633e8ec99bc35dc395168"},
    }}},
    Profile{"51ca63bbc660e0826943c60da67606f6bcb4b3b519528b5e0548c68c9423a323",{{
        Range{0x135d50,0x441,"746a73bf7420a8fe7922fa305d095f2d74bceafe05e364c748975777896149c0"},
        Range{0x133ad0,0x1c4,"0899940b099ac693f4a35c1d8118d1f0c5297fba07fa40d6d542505a60bef500"},
        Range{0x1a63bf0,0xf3,"7b7a1ce0934aba4c03bf116c4765482862b365c6fd5deda152feb3a6258e6005"},
        Range{0x19c3800,0x3,"01cb47d078b4841b8408ec4fe278efa83115c6f6e101972987507d2b2b57dcf0"},
        Range{0x19c3810,0x3,"e18aacce29affcdddaa5f641ac1ec12552e0fe9d066e6408941b1792818b8619"},
        Range{0x19c3820,0x3,"e18aacce29affcdddaa5f641ac1ec12552e0fe9d066e6408941b1792818b8619"},
        Range{0x19d19a5,0x2a,"ada37c92bc7c72b6159dd996aaa13738623f375dff1633e8ec99bc35dc395168"},
    }}},
};
}
