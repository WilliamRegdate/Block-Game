#ifndef LIGHT_H
#define LIGHT_H

#include <cstdint>


class LightMap
{
    public:
        static constexpr int SIZE = 32;

        Light&       At(int x, int y, int z)       { return map[Index(x, y, z)]; }
        const Light& At(int x, int y, int z) const { return map[Index(x, y, z)]; }

    private:
        static int Index(int x, int y, int z) { return x + SIZE * (y + SIZE * z); }

        Light map[SIZE * SIZE * SIZE];
};


class Light
{  
    private:
        //R , G, B, S
        uint16_t light;

    public:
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
};


#endif