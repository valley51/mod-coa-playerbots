#ifndef COA_BOT_APPEARANCE_H
#define COA_BOT_APPEARANCE_H

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

namespace BotAppearance
{
struct Section
{
    std::uint32_t Race;
    std::uint32_t Gender;
    std::uint32_t GenType;
    std::uint32_t Flags;
    std::uint32_t Type;
    std::uint32_t Color;
};

struct Appearance
{
    std::uint32_t Skin;
    std::uint32_t Face;
    std::uint32_t HairStyle;
    std::uint32_t HairColor;
    std::uint32_t FacialStyle;
};

template<class Pick>
std::optional<Appearance> Select(std::vector<Section> const& sections, std::uint32_t race,
    std::uint32_t gender, Pick pick)
{
    std::vector<Section const*> skins, faces, hairs, facialHair, underwear;
    for (auto const& section : sections)
    {
        if (section.Race != race || section.Gender != gender || !(section.Flags & 1)
            || section.Type > 255 || section.Color > 255)
            continue;
        switch (section.GenType)
        {
            case 0:
                if (!section.Type)
                    skins.push_back(&section);
                break;
            case 1:
                faces.push_back(&section);
                break;
            case 2:
                facialHair.push_back(&section);
                break;
            case 3:
                hairs.push_back(&section);
                break;
            case 4:
                if (!section.Type)
                    underwear.push_back(&section);
                break;
        }
    }

    auto hasColor = [](auto const& rows, std::uint32_t color)
    {
        return std::any_of(rows.begin(), rows.end(), [color](Section const* row) { return row->Color == color; });
    };
    std::erase_if(skins, [&](Section const* skin)
    {
        return !hasColor(faces, skin->Color) || (!underwear.empty() && !hasColor(underwear, skin->Color));
    });
    std::erase_if(hairs, [&](Section const* hair)
    {
        return !facialHair.empty() && !hasColor(facialHair, hair->Color);
    });
    if (skins.empty() || hairs.empty())
        return std::nullopt;

    Section const* skin = skins[pick(skins.size())];
    std::erase_if(faces, [&](Section const* face) { return face->Color != skin->Color; });
    Section const* face = faces[pick(faces.size())];
    Section const* hair = hairs[pick(hairs.size())];
    std::erase_if(facialHair, [&](Section const* facial) { return facial->Color != hair->Color; });
    std::uint32_t facialStyle = facialHair.empty() ? 0 : facialHair[pick(facialHair.size())]->Type;
    return Appearance{skin->Color, face->Type, hair->Type, hair->Color, facialStyle};
}
}

#endif
