/**
 * @file tests/unit/platform/linux/test_kwin_text.cpp
 * @brief Validate Unicode decoding and ensure text never gains an implicit Return.
 */
#include "src/platform/linux/kwin_text.h"

#include <gtest/gtest.h>

TEST(KwinTextTest, EncodesAccentsPunctuationEuroAndEmojiWithoutAnImplicitReturn) {
  const auto result = kwin::text_keysyms("año ¿qué? ¡sí! €😀");
  ASSERT_TRUE(result);
  EXPECT_EQ(*result, (std::vector<std::uint32_t> {'a', 0xF1, 'o', ' ', 0xBF, 'q', 'u', 0xE9, '?', ' ', 0xA1, 's', 0xED, '!', ' ', 0x010020AC, 0x0101F600}));
}

TEST(KwinTextTest, EmitsReturnAndTabOnlyWhenExplicitlyPresentInText) {
  const auto result = kwin::text_keysyms("a\n\tb");
  ASSERT_TRUE(result);
  EXPECT_EQ(*result, (std::vector<std::uint32_t> {'a', 0xFF0D, 0xFF09, 'b'}));
  EXPECT_TRUE(kwin::text_keysyms("")->empty());
}

TEST(KwinTextTest, RejectsMalformedUtf8SurrogatesAndControlCodesBeforeAnyInjection) {
  for (const auto text : {"\xC0\xAF", "\xED\xA0\x80", "\xF4\x90\x80\x80", "\xF5\x80\x80\x80", "\xE2\x82", "\xC2x", "\x80", "\x7F", "\x01", "\xE0\x80\x80"}) {
    EXPECT_FALSE(kwin::text_keysyms(text)) << text;
  }
}

#ifdef SUNSHINE_BUILD_KWIN
#include <linux/input-event-codes.h>

TEST(KwinTextTest, SharedKeyboardMapsPositionsAndBothModifierSides) {
  EXPECT_EQ(kwin::evdev_key(0x41), KEY_A);
  EXPECT_EQ(kwin::evdev_key(0x4F), KEY_O);
  EXPECT_EQ(kwin::evdev_key(0x0D), KEY_ENTER);
  EXPECT_EQ(kwin::evdev_key(0xA1), KEY_RIGHTSHIFT);
  EXPECT_EQ(kwin::evdev_key(0xA3), KEY_RIGHTCTRL);
  EXPECT_EQ(kwin::evdev_key(0xA5), KEY_RIGHTALT);
  EXPECT_EQ(kwin::evdev_key(0x5B), KEY_LEFTMETA);
  EXPECT_EQ(kwin::evdev_key(0x2C), KEY_SYSRQ);
  EXPECT_EQ(kwin::evdev_key(0x87), KEY_F24);
  EXPECT_EQ(kwin::evdev_key(0x5D), KEY_COMPOSE);
  EXPECT_EQ(kwin::evdev_key(0x13), KEY_PAUSE);
  EXPECT_EQ(kwin::evdev_key(0x0C), KEY_CLEAR);
  EXPECT_EQ(kwin::evdev_key(0xA6), KEY_BACK);
  EXPECT_EQ(kwin::evdev_key(0xA7), KEY_FORWARD);
  EXPECT_EQ(kwin::evdev_key(0xA8), KEY_REFRESH);
  EXPECT_EQ(kwin::evdev_key(0xAD), KEY_MUTE);
  EXPECT_EQ(kwin::evdev_key(0xAE), KEY_VOLUMEDOWN);
  EXPECT_EQ(kwin::evdev_key(0xAF), KEY_VOLUMEUP);
  EXPECT_EQ(kwin::evdev_key(0xB3), KEY_PLAYPAUSE);
  EXPECT_EQ(kwin::evdev_key(0xB4), KEY_MAIL);
  EXPECT_EQ(kwin::evdev_key(0), -1);
}
TEST(KwinTextTest, EveryDesktopClientPositionHasAnEvdevMapping) {
  for (const auto key : {0x08, 0x09, 0x0C, 0x0D, 0x13, 0x14, 0x1B, 0x1C, 0x1D,
                        0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28,
                        0x29, 0x2B, 0x2C, 0x2D, 0x2E, 0x2F, 0x5B, 0x5C, 0x5D,
                        0x6A, 0x6B, 0x6C, 0x6D, 0x6E, 0x6F, 0x90, 0x91,
                        0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6, 0xA7, 0xA8,
                        0xA9, 0xAA, 0xAB, 0xAC, 0xBA, 0xBB, 0xBC, 0xBD, 0xBE,
                        0xBF, 0xC0, 0xDB, 0xDC, 0xDD, 0xDE, 0xE2}) {
    EXPECT_GE(kwin::evdev_key(key), 0) << key;
  }
  for (int key = 0x30; key <= 0x39; ++key) EXPECT_GE(kwin::evdev_key(key), 0);
  for (int key = 0x41; key <= 0x5A; ++key) EXPECT_GE(kwin::evdev_key(key), 0);
  for (int key = 0x60; key <= 0x69; ++key) EXPECT_GE(kwin::evdev_key(key), 0);
  for (int key = 0x70; key <= 0x87; ++key) EXPECT_GE(kwin::evdev_key(key), 0);
}

#endif
