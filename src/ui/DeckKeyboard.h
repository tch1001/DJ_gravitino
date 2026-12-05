// One keyboard layout for deck input and its visible hints. Pad keys follow
// the selected bank, keeping computer and controller performance equivalent.
#pragma once
#include <Qt>
#include <array>

namespace gvt {
inline constexpr std::array<int, 2> kDeckPlayKeys{Qt::Key_E, Qt::Key_I};
inline constexpr std::array<int, 2> kDeckJumpBackKeys{Qt::Key_W, Qt::Key_U};
inline constexpr std::array<int, 2> kDeckJumpForwardKeys{Qt::Key_R, Qt::Key_O};
inline constexpr std::array<std::array<int, 8>, 2> kDeckPadKeys{{
    {Qt::Key_A, Qt::Key_S, Qt::Key_D, Qt::Key_F, Qt::Key_Z, Qt::Key_X, Qt::Key_C, Qt::Key_V},
    {Qt::Key_J, Qt::Key_K, Qt::Key_L, Qt::Key_Semicolon, Qt::Key_M, Qt::Key_Comma, Qt::Key_Period, Qt::Key_Slash}
}};

// Qt reports the shifted symbol for these pad keys on a US keyboard.
inline constexpr int unshiftedDeckPadKey(int key)
{
    switch (key) {
    case Qt::Key_Colon: return Qt::Key_Semicolon;
    case Qt::Key_Less: return Qt::Key_Comma;
    case Qt::Key_Greater: return Qt::Key_Period;
    case Qt::Key_Question: return Qt::Key_Slash;
    default: return key;
    }
}
} // namespace gvt
