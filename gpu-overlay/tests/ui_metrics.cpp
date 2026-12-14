#include "../source/frame.hpp"
#include "../source/ui_metrics.hpp"
#include "../source/utf8.hpp"

#include <cassert>

using namespace stage1;

int main() {
    const auto measure = [](std::string_view text, int size) {
        int width = 0;
        for (size_t pos = 0; pos < text.size();) {
            const auto item = utf8Next(text, pos);
            pos = item.next;
            width += item.codepoint == ' ' ? size / 3 : size * 2 / 3;
        }
        return width;
    };
    for (const auto row : {
        std::initializer_list<Hint>{{"B", "Назад"}, {"A", "Выбор"}, {"L/R", "Вкладки"}},
        std::initializer_list<Hint>{{"A", "Играть"}, {"X", "Убрать"}, {"ZL", "Очистить"}},
        std::initializer_list<Hint>{{"B", "Назад"}, {"Y", "Играть"}, {"X", "Убрать"}, {"←/→", "Порядок"}}
    }) {
        assert(hintRowWidth(row, hintSize(row, measure), measure) <= ContentWidth);
    }
    assert(measure("100%", 20) <= SettingsValueWidth);
    for (auto language : {UiLanguage::En, UiLanguage::Ru})
        assert(measure(text(language, DrawerVolumeLabel), DrawerVolumeLabelSize) <= DrawerVolumeLabelWidth);
    assert(measure("100%", DrawerVolumeValueSize) <= DrawerVolumeValueWidth);
    static_assert(DrawerVolumeLabelX + DrawerVolumeLabelWidth < DrawerVolumeValueX);
    static_assert(HeaderRuleY - Panel.y == Panel.y + Panel.h - FooterRuleY);
    static_assert(TabCenterY == (Panel.y + HeaderRuleY) / 2);
    static_assert(TabCenterY - TabHitHeight / 2 > Panel.y && TabCenterY + TabHitHeight / 2 < HeaderRuleY);
    static_assert(ListTop - 13 > HeaderRuleY && CoverY > ListTop);
    static_assert(DrawerHandleTop > TransportY + 34 && DrawerHandleY < FooterRuleY);
    for (auto language : {UiLanguage::En, UiLanguage::Ru}) {
        const auto tabs = fitTabs(language, measure);
        assert(tabs.used <= ContentWidth);
        for (unsigned i = 0; i < TabLabels.size(); ++i)
            assert(tabs.widths[i] >= measure(text(language, TabLabels[i]), tabs.size) + TabPadding * 2);
    }
    for (const auto row : {
        std::initializer_list<Hint>{{"B", "Назад"}, {"A", "Выбор"}, {"L/R", "Вкладки"}, {"Y", "Пауза"}},
        std::initializer_list<Hint>{{"B", "Вверх"}, {"A", "Открыть / добавить"}, {"L/R", "Вкладки"}},
        std::initializer_list<Hint>{{"X", "Добавить папку"}, {"ZR", "Автозагрузка"}}
    })
        assert(hintRowWidth(row, hintSize(row, measure), measure) <= ContentWidth);
}
