#ifndef LIGHT_H
#define LIGHT_H

#include <cstdint>
#include <memory>
#include <array>



class Light
{  
    private:
        //R, G, B, S
        uint16_t light = 0x0000;

    public:
        bool operator==(const Light& other){return light == other.light;}

        uint8_t GetRed() { return light & 0xF;}
        uint8_t GetGreen() { return (light >> 4) & 0xF;}
        uint8_t GetBlue() { return (light >> 8) & 0xF;}
        uint8_t GetSky() { return (light >> 12) & 0xF;}

        void SetRed(uint8_t value)   { light = (light & 0xFFF0) | (value & 0xF); }
        void SetGreen(uint8_t value) { light = (light & 0xFF0F) | ((value & 0xF) << 4); }
        void SetBlue(uint8_t value)  { light = (light & 0xF0FF) | ((value & 0xF) << 8); }
        void SetSky(uint8_t value)   { light = (light & 0x0FFF) | ((value & 0xF) << 12); }

        void GetLight(uint8_t& red, uint8_t& green, uint8_t& blue, uint8_t& sky) {red = GetRed(); blue = GetBlue(); green = GetGreen(); sky = GetSky();}
        void SetLight(uint8_t red, uint8_t green, uint8_t blue, uint8_t sky) { light = static_cast<uint16_t>( (red   & 0xF) | ((green & 0xF) << 4) | ((blue  & 0xF) << 8) | ((sky   & 0xF) << 12));} 
        
        uint16_t Packed() const { return light; }
};

class LightMap
{
    public:
        static constexpr int SIZE = 32;
        static constexpr int VOLUME = SIZE * SIZE * SIZE;

        explicit LightMap(Light fill = {}) : uniform(fill) {}
        LightMap(const LightMap& o)            // deep copy, for copy-on-write
            : uniform(o.uniform),
            dense(o.dense ? std::make_unique<Dense>(*o.dense) : nullptr) {}

        Light Get(int x, int y, int z) const
        {
            return dense ? (*dense)[Index(x, y, z)] : uniform;
        }

        void Set(int x, int y, int z, Light v)
        {
            if (!dense)
            {
                if (v == uniform) return;
                dense = std::make_unique<Dense>();
                dense->fill(uniform);
            }
            (*dense)[Index(x, y, z)] = v;
        }
        bool IsUniform() const { return !dense; }
        const Light* Data() const { return dense.get()->data(); }

    private:
        using Dense = std::array<Light, VOLUME>;
        static int Index(int x, int y, int z) { return x + SIZE * (y + SIZE * z); }

        Light uniform;
        std::unique_ptr<Dense> dense;
};


#endif