// All draws on a cutaway use the same screen-space coverage mask.
void apply_tile_fade(float2 position, float amount)
{
    if (amount > 0.001) {
        static const float bayer4x4[16] = {
             0.0 / 16.0,  8.0 / 16.0,  2.0 / 16.0, 10.0 / 16.0,
            12.0 / 16.0,  4.0 / 16.0, 14.0 / 16.0,  6.0 / 16.0,
             3.0 / 16.0, 11.0 / 16.0,  1.0 / 16.0,  9.0 / 16.0,
            15.0 / 16.0,  7.0 / 16.0, 13.0 / 16.0,  5.0 / 16.0,
        };
        const uint2 pix = uint2(position) & 3u;
        const float threshold = bayer4x4[(pix.y << 2u) | pix.x] + (0.5 / 16.0);
        if ((1.0 - amount) < threshold) {
            discard;
        }
    }
}
