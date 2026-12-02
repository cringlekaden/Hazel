#include "encoder/basisu_comp.h"
#include <fstream>
#include <string>
int main(int argc, char **argv)
{
    if (argc != 2 || !basisu::basisu_encoder_init()) return 1;
    basisu::job_pool jobs(1);
    for (unsigned mode = 0; mode < 3; ++mode)
        for (bool alpha : {false, true})
        {
            basisu::basis_compressor_params params;
            params.m_pJob_pool = &jobs;
            params.m_status_output = false;
            params.m_create_ktx2_file = true;
            params.m_uastc = mode != 0;
            params.m_quality_level = 192;
            params.set_srgb_options(mode != 2);
            params.m_ktx2_uastc_supercompression = mode == 2 ? basist::KTX2_SS_ZSTANDARD : basist::KTX2_SS_NONE;
            params.m_source_mipmap_images.resize(1);
            for (unsigned level = 0; level < 5; ++level) {
                basisu::image image(16 >> level, std::max(1u, 8u >> level));
                image.set_all(basisu::color_rgba(40 + 40 * level, 200 - 30 * level,
                    70 + 20 * level, alpha ? 64 + 40 * level : 255));
                if (!level) params.m_source_images.push_back(image);
                else params.m_source_mipmap_images[0].push_back(image);
            }
            basisu::basis_compressor encoder;
            if (!encoder.init(params) || encoder.process() != basisu::basis_compressor::cECSuccess)
                return 2;
            auto bytes = encoder.get_output_ktx2_file();
            // The encoder tags its linear output BT.709. glTF data maps require unspecified primaries.
            if (mode == 2) {
                const size_t dfd = size_t(bytes[48]) | (size_t(bytes[49]) << 8) |
                    (size_t(bytes[50]) << 16) | (size_t(bytes[51]) << 24);
                bytes[dfd + 13] = 0;
            }
            std::string name = mode == 0 ? "ETC1S" : mode == 1 ? "UASTC" : "UASTC-Zstandard";
            std::ofstream file(std::string(argv[1]) + "/" + name + (alpha ? "-RGBA.ktx2" : "-RGB.ktx2"),
                std::ios::binary);
            file.write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
            if (!file) return 3;
        }
}
