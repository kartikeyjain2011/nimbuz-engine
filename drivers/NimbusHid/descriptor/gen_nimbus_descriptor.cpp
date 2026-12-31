/*++

gen_nimbus_descriptor.cpp - host generator for the Nimbus virtual HID report
descriptor, built entirely through the 1:1 C++ port of microsoft/hidtools
"Waratah" (../inc/WaratahHidEngine.h).

It constructs the SAME two-collection device described by nimbus.wara
(keyboard report ID 1 + mouse report ID 2) item-by-item using the Waratah
ShortItem classes, emits the wire bytes with Waratah's own encoding, and prints
them in the exact format of ../inc/NimbusHidDescriptors.h. The emitted bytes are
byte-identical to the committed g_NimbusHidReportDescriptor[].

Build + run (any host toolchain; no kernel headers needed):
    cl /std:c++17 /EHsc gen_nimbus_descriptor.cpp /Fe:gen.exe   (MSVC)
    g++ -std=c++17 gen_nimbus_descriptor.cpp -o gen            (GCC/Clang)
    ./gen > ../inc/NimbusHidDescriptors.generated.h

MIT License - (c) 2025 NimbusPlay; Waratah algorithm (c) Microsoft.
--*/

#include "../inc/WaratahHidEngine.h"

#include <cstdio>
#include <memory>

namespace hid = nsdk::hid;
using hid::HidConstants::MainItemCollectionKind;
using hid::HidConstants::MainDataItemModificationKind;
using hid::HidConstants::MainDataItemGroupingKind;
using hid::HidConstants::MainDataItemRelationKind;

// USB-IF HID Usage Pages used here.
constexpr std::uint16_t kPageGenericDesktop = 0x01;
constexpr std::uint16_t kPageKeyboard       = 0x07;
constexpr std::uint16_t kPageLeds           = 0x08;
constexpr std::uint16_t kPageButton         = 0x09;
constexpr std::uint16_t kPageConsumer       = 0x0C;

// ---------------------------------------------------------------------------
// Boot-keyboard Usage Minimum (0). Waratah's UsageItem refuses UsageId 0 by
// policy (its arrays start at 1 / null-state via logical-min 1). The USB-IF
// boot keyboard (HID 1.11 Appendix B.1) legitimately uses "Usage Minimum (0)"
// so logical 0 == "no key". This thin item reuses the engine's exact Local
// UsageMinimum prefix + truncation encoding (it only lifts the id!=0 guard).
// ---------------------------------------------------------------------------
class BootKeyboardUsageMinimumItem : public hid::UsageItem {
public:
    explicit BootKeyboardUsageMinimumItem(std::uint16_t usagePage)
        : hid::UsageItem(usagePage, /*placeholder*/ 1, /*extended*/ false) {
        itemTag_ = static_cast<int>(hid::HidConstants::LocalItemKind::UsageMinimum);
        usageId_ = 0;  // boot keyboard Usage Minimum (0)
    }
protected:
    std::vector<std::uint8_t> GenerateItemData() const override {
        // EncodeToBytesWithTruncation(UInt16 0) -> single 0 byte (engine rule).
        return EncodeToBytesWithTruncation(static_cast<std::uint16_t>(0));
    }
};

static std::unique_ptr<hid::InputItem> MakeInput(MainDataItemModificationKind mod,
                                                 MainDataItemGroupingKind grp,
                                                 MainDataItemRelationKind rel) {
    auto item = std::make_unique<hid::InputItem>();
    item->modificationKind = mod;
    item->groupingKind = grp;
    item->relationKind = rel;
    return item;
}

static std::unique_ptr<hid::OutputItem> MakeOutput(MainDataItemModificationKind mod,
                                                   MainDataItemGroupingKind grp) {
    auto item = std::make_unique<hid::OutputItem>();
    item->modificationKind = mod;
    item->groupingKind = grp;
    item->relationKind = MainDataItemRelationKind::Absolute;
    return item;
}

static hid::Descriptor BuildNimbusDescriptor() {
    using namespace hid;
    const auto kData = MainDataItemModificationKind::Data;
    const auto kConst = MainDataItemModificationKind::Constant;
    const auto kVar = MainDataItemGroupingKind::Variable;
    const auto kArray = MainDataItemGroupingKind::Array;
    const auto kAbs = MainDataItemRelationKind::Absolute;
    const auto kRel = MainDataItemRelationKind::Relative;

    Descriptor d;

    // ===================== Keyboard collection (Report ID 1) =====================
    d.Add(std::make_unique<UsagePageItem>(kPageGenericDesktop));
    d.Add(std::make_unique<UsageItem>(kPageGenericDesktop, 0x06, false));  // Keyboard
    d.Add(std::make_unique<CollectionItem>(MainItemCollectionKind::Application));
    d.Add(std::make_unique<ReportIdItem>(1));

    // 8 modifier bits (0xE0..0xE7).
    d.Add(std::make_unique<UsagePageItem>(kPageKeyboard));
    d.Add(std::make_unique<UsageMinimumItem>(kPageKeyboard, 0xE0, false));
    d.Add(std::make_unique<UsageMaximumItem>(kPageKeyboard, 0xE7, false));
    d.Add(std::make_unique<LogicalMinimumItem>(0));
    d.Add(std::make_unique<LogicalMaximumItem>(1));
    d.Add(std::make_unique<ReportSizeItem>(1));
    d.Add(std::make_unique<ReportCountItem>(8));
    d.Add(MakeInput(kData, kVar, kAbs));

    // Reserved constant byte.
    d.Add(std::make_unique<ReportCountItem>(1));
    d.Add(std::make_unique<ReportSizeItem>(8));
    d.Add(MakeInput(kConst, kVar, kAbs));

    // LED output report (5 LEDs + 3 pad). Logical 0/1 carries over from modifiers.
    d.Add(std::make_unique<UsagePageItem>(kPageLeds));
    d.Add(std::make_unique<UsageMinimumItem>(kPageLeds, 0x01, false));
    d.Add(std::make_unique<UsageMaximumItem>(kPageLeds, 0x05, false));
    d.Add(std::make_unique<ReportCountItem>(5));
    d.Add(std::make_unique<ReportSizeItem>(1));
    d.Add(MakeOutput(kData, kVar));
    d.Add(std::make_unique<ReportCountItem>(1));
    d.Add(std::make_unique<ReportSizeItem>(3));
    d.Add(MakeOutput(kConst, kVar));

    // 6-key array (Usage Min 0 .. Max 0x65), boot keyboard 6-key rollover.
    d.Add(std::make_unique<UsagePageItem>(kPageKeyboard));
    d.Add(std::make_unique<BootKeyboardUsageMinimumItem>(kPageKeyboard));
    d.Add(std::make_unique<UsageMaximumItem>(kPageKeyboard, 0x65, false));
    d.Add(std::make_unique<LogicalMinimumItem>(0));
    d.Add(std::make_unique<LogicalMaximumItem>(0x65));
    d.Add(std::make_unique<ReportSizeItem>(8));
    d.Add(std::make_unique<ReportCountItem>(6));
    d.Add(MakeInput(kData, kArray, kAbs));
    d.Add(std::make_unique<EndCollectionItem>());

    // ======================= Mouse collection (Report ID 2) ======================
    d.Add(std::make_unique<UsagePageItem>(kPageGenericDesktop));
    d.Add(std::make_unique<UsageItem>(kPageGenericDesktop, 0x02, false));  // Mouse
    d.Add(std::make_unique<CollectionItem>(MainItemCollectionKind::Application));
    d.Add(std::make_unique<ReportIdItem>(2));
    d.Add(std::make_unique<UsageItem>(kPageGenericDesktop, 0x01, false));  // Pointer
    d.Add(std::make_unique<CollectionItem>(MainItemCollectionKind::Physical));

    // 5 buttons + 3 pad.
    d.Add(std::make_unique<UsagePageItem>(kPageButton));
    d.Add(std::make_unique<UsageMinimumItem>(kPageButton, 0x01, false));
    d.Add(std::make_unique<UsageMaximumItem>(kPageButton, 0x05, false));
    d.Add(std::make_unique<LogicalMinimumItem>(0));
    d.Add(std::make_unique<LogicalMaximumItem>(1));
    d.Add(std::make_unique<ReportCountItem>(5));
    d.Add(std::make_unique<ReportSizeItem>(1));
    d.Add(MakeInput(kData, kVar, kAbs));
    d.Add(std::make_unique<ReportCountItem>(1));
    d.Add(std::make_unique<ReportSizeItem>(3));
    d.Add(MakeInput(kConst, kVar, kAbs));

    // 16-bit relative X / Y.
    d.Add(std::make_unique<UsagePageItem>(kPageGenericDesktop));
    d.Add(std::make_unique<UsageItem>(kPageGenericDesktop, 0x30, false));  // X
    d.Add(std::make_unique<UsageItem>(kPageGenericDesktop, 0x31, false));  // Y
    d.Add(std::make_unique<LogicalMinimumItem>(-32768));
    d.Add(std::make_unique<LogicalMaximumItem>(32767));
    d.Add(std::make_unique<ReportSizeItem>(16));
    d.Add(std::make_unique<ReportCountItem>(2));
    d.Add(MakeInput(kData, kVar, kRel));

    // 8-bit vertical wheel.
    d.Add(std::make_unique<UsageItem>(kPageGenericDesktop, 0x38, false));  // Wheel
    d.Add(std::make_unique<LogicalMinimumItem>(-127));
    d.Add(std::make_unique<LogicalMaximumItem>(127));
    d.Add(std::make_unique<ReportSizeItem>(8));
    d.Add(std::make_unique<ReportCountItem>(1));
    d.Add(MakeInput(kData, kVar, kRel));

    // 8-bit horizontal wheel (Consumer AC Pan = 0x0238).
    d.Add(std::make_unique<UsagePageItem>(kPageConsumer));
    d.Add(std::make_unique<UsageItem>(kPageConsumer, 0x0238, false));  // AC Pan
    d.Add(std::make_unique<LogicalMinimumItem>(-127));
    d.Add(std::make_unique<LogicalMaximumItem>(127));
    d.Add(std::make_unique<ReportSizeItem>(8));
    d.Add(std::make_unique<ReportCountItem>(1));
    d.Add(MakeInput(kData, kVar, kRel));

    d.Add(std::make_unique<EndCollectionItem>());  // Physical
    d.Add(std::make_unique<EndCollectionItem>());  // Application

    return d;
}

int main() {
    hid::Descriptor d = BuildNimbusDescriptor();
    std::vector<std::uint8_t> bytes = d.Generate();

    std::printf("// Generated by gen_nimbus_descriptor.cpp (Waratah 1:1 engine port).\n");
    std::printf("// Total descriptor size: %zu bytes.\n", bytes.size());
    std::printf("static const unsigned char g_NimbusHidReportDescriptor[] =\n{\n");
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (i % 12 == 0) {
            std::printf("    ");
        }
        std::printf("0x%02X,", bytes[i]);
        std::printf((i % 12 == 11) ? "\n" : " ");
    }
    std::printf("\n};\n");
    return 0;
}
