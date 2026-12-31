/*++

WaratahHidEngine.h - 1:1 C++ port of the microsoft/hidtools "Waratah" HID
report-descriptor item-encoding engine.

Source (MIT, (c) Microsoft Corporation): https://github.com/microsoft/hidtools
  Waratah/HidEngine/ReportDescriptorItems/*.cs   (ShortItem + concrete items)
  Waratah/HidSpecification/HidConstants.cs        (item tags / bit layout)

This is a faithful, line-for-line translation of Waratah's wire-byte emission:
  * HidConstants enums (ShortItemTypeKind / GlobalItemKind / LocalItemKind /
    MainItemKind / MainItemCollectionKind + the MainData bit positions).
  * ShortItem::GeneratePrefix  (BaseHidItemAttribute.GeneratePrefixInternal).
  * ShortItem::EncodeToBytesWithTruncation  (Int32 / UInt16 / UInt32 overloads).
  * Every concrete item (UsagePage, Usage, UsageMinimum, UsageMaximum,
    LogicalMinimum, LogicalMaximum, ReportSize, ReportCount, ReportId,
    Input, Output, Collection, EndCollection).

Header-only, C++17, host/user-mode (uses std::vector). Used by the descriptor
generator (descriptor/gen_nimbus_descriptor.cpp) to emit the kernel driver's
report descriptor with Waratah's own algorithm. NOT compiled into the KMDF
driver itself (the driver consumes the generated const byte array).

MIT License - port (c) 2025 NimbusPlay; original algorithm (c) Microsoft.
--*/

#ifndef NIMBUS_WARATAH_HID_ENGINE_H
#define NIMBUS_WARATAH_HID_ENGINE_H

#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace nsdk {
namespace hid {

// ===========================================================================
// HidConstants.cs  (Microsoft.HidTools.HidSpecification.HidConstants)
// ===========================================================================
namespace HidConstants {

// hid_11:6.2.2.2 bType.
enum class ShortItemTypeKind : int {
    Main   = 0x0,  // 0b00
    Global = 0x1,  // 0b01
    Local  = 0x2,  // 0b10
};

enum class GlobalItemKind : int {
    UsagePage       = 0x0,  // 0b0000
    LogicalMinimum  = 0x1,  // 0b0001
    LogicalMaximum  = 0x2,  // 0b0010
    PhysicalMinimum = 0x3,  // 0b0011
    PhysicalMaximum = 0x4,  // 0b0100
    UnitExponent    = 0x5,  // 0b0101
    Unit            = 0x6,  // 0b0110
    ReportSize      = 0x7,  // 0b0111
    ReportId        = 0x8,  // 0b1000
    ReportCount     = 0x9,  // 0b1001
    Push            = 0xA,  // 0b1010
    Pop             = 0xB,  // 0b1011
};

enum class LocalItemKind : int {
    Usage             = 0x0,  // 0b0000
    UsageMinimum      = 0x1,  // 0b0001
    UsageMaximum      = 0x2,  // 0b0010
    DesignatorIndex   = 0x3,  // 0b0011
    DesignatorMinimum = 0x4,  // 0b0100
    DesignatorMaximum = 0x5,  // 0b0101
    StringIndex       = 0x7,  // 0b0111
    StringMinimum     = 0x8,  // 0b1000
    StringMaximum     = 0x9,  // 0b1001
    Delimiter         = 0xA,  // 0b1010
};

enum class MainItemKind : int {
    Input         = 0x8,  // 0b1000
    Output        = 0x9,  // 0b1001
    Feature       = 0xB,  // 0b1011
    Collection    = 0xA,  // 0b1010
    EndCollection = 0xC,  // 0b1100
};

enum class MainItemCollectionKind : int {
    Physical      = 0x00,
    Application   = 0x01,
    Logical       = 0x02,
    Report        = 0x03,
    NamedArray    = 0x04,
    UsageSwitch   = 0x05,
    UsageModifier = 0x06,
    VendorDefined = 0xFF,
};

// MainData item kinds. The (byteNumber, bitPosition) pairs are the
// [MainDataItem(byte,bit)] attributes from HidConstants.cs.
enum class MainDataItemModificationKind  : int { Data = 0, Constant = 1 };           // (0,0)
enum class MainDataItemGroupingKind      : int { Array = 0, Variable = 1 };          // (0,1)
enum class MainDataItemRelationKind      : int { Absolute = 0, Relative = 1 };       // (0,2)
enum class MainDataItemWrappingKind      : int { NoWrap = 0, Wrap = 1 };             // (0,3)
enum class MainDataItemLinearityKind     : int { Linear = 0, NonLinear = 1 };        // (0,4)
enum class MainDataItemPreferenceStateKind : int { PreferredState = 0, NoPreferredState = 1 }; // (0,5)
enum class MainDataItemMeaningfulDataKind  : int { NoNullPosition = 0, NullState = 1 };        // (0,6)
enum class MainDataItemVolatilityKind    : int { NonVolatile = 0, Volatile = 1 };    // (0,7)
enum class MainDataItemContingentKind    : int { BitField = 0, BufferedBytes = 1 };  // (1,0)

constexpr int ReportIdMinimum = 1;
constexpr int ReportIdMaximum = 255;
constexpr int SizeInBitsMinimum = 1;
constexpr int SizeInBitsMaximum = 32;
constexpr int ReportCountMinimum = 1;
constexpr int ReportCountMaximum = 0xFFFF;  // UInt16.MaxValue
constexpr int VendorCollectionKindStart = 0x80;
constexpr int VendorCollectionKindEnd = 0xFF;

}  // namespace HidConstants

// ===========================================================================
// Medallion.Bits.SetBit (used by Input/OutputItem.GenerateItemData)
// ===========================================================================
inline std::uint8_t SetBit(std::uint8_t value, int position) {
    return static_cast<std::uint8_t>(value | (1u << position));
}

// ===========================================================================
// ShortItem.cs  (Microsoft.HidTools.HidEngine.ReportDescriptorItems.ShortItem)
// ===========================================================================
class ShortItem {
public:
    virtual ~ShortItem() = default;

    // ShortItem.WireRepresentation(): prefix byte + 0..4 data bytes.
    std::vector<std::uint8_t> WireRepresentation() const {
        std::vector<std::uint8_t> dataBytes = this->GenerateItemData();
        std::vector<std::uint8_t> prefix = this->GeneratePrefix(static_cast<int>(dataBytes.size()));
        prefix.insert(prefix.end(), dataBytes.begin(), dataBytes.end());
        return prefix;
    }

protected:
    // ShortItem.GenerateItemData() - 2..5 data bytes for this item.
    virtual std::vector<std::uint8_t> GenerateItemData() const = 0;

    // The item type + tag that select the prefix encoding. Each concrete item
    // sets these (mirrors the [GlobalItem]/[MainItem]/[LocalItem] attribute).
    HidConstants::ShortItemTypeKind itemType_;
    int itemTag_;

    // ShortItem.EncodeToBytesWithTruncation(UInt16) - drop leading zero bytes.
    static std::vector<std::uint8_t> EncodeToBytesWithTruncation(std::uint16_t encodeValue) {
        std::vector<std::uint8_t> intBytes = {
            static_cast<std::uint8_t>(encodeValue & 0xFF),
            static_cast<std::uint8_t>((encodeValue >> 8) & 0xFF),
        };
        if (encodeValue > 0) {
            while (intBytes.back() == 0) {
                intBytes.pop_back();
            }
            // (UInt16 can never produce a 3-byte intermediate.)
        } else {
            intBytes = {0};
        }
        return intBytes;
    }

    // ShortItem.EncodeToBytesWithTruncation(UInt32).
    static std::vector<std::uint8_t> EncodeToBytesWithTruncation(std::uint32_t encodeValue) {
        std::vector<std::uint8_t> intBytes = {
            static_cast<std::uint8_t>(encodeValue & 0xFF),
            static_cast<std::uint8_t>((encodeValue >> 8) & 0xFF),
            static_cast<std::uint8_t>((encodeValue >> 16) & 0xFF),
            static_cast<std::uint8_t>((encodeValue >> 24) & 0xFF),
        };
        if (encodeValue > 0) {
            while (intBytes.back() == 0) {
                intBytes.pop_back();
            }
            if (intBytes.size() == 3) {
                intBytes.push_back(0x00);
            }
        } else {
            intBytes = {0};
        }
        return intBytes;
    }

    // ShortItem.EncodeToBytesWithTruncation(Int32) - signed truncation.
    static std::vector<std::uint8_t> EncodeToBytesWithTruncation(std::int32_t encodeValue) {
        std::uint32_t u = static_cast<std::uint32_t>(encodeValue);
        std::vector<std::uint8_t> intBytes = {
            static_cast<std::uint8_t>(u & 0xFF),
            static_cast<std::uint8_t>((u >> 8) & 0xFF),
            static_cast<std::uint8_t>((u >> 16) & 0xFF),
            static_cast<std::uint8_t>((u >> 24) & 0xFF),
        };
        if (encodeValue < 0) {
            // Remove unnecessary all-1's bytes (keep sign bit of preceding byte).
            while (intBytes.back() == 0xFF && intBytes.size() > 1 &&
                   BitSet(intBytes[intBytes.size() - 2], 7)) {
                intBytes.pop_back();
            }
            if (intBytes.size() == 3) {
                intBytes.push_back(0xFF);
            }
        } else if (encodeValue > 0) {
            // Remove unnecessary all-0's bytes (preserve a needed sign bit).
            while (intBytes.back() == 0 && intBytes.size() > 1 &&
                   !BitSet(intBytes[intBytes.size() - 2], 7)) {
                intBytes.pop_back();
            }
            if (intBytes.size() == 3) {
                intBytes.push_back(0x00);
            }
        } else {
            intBytes = {0};
        }
        return intBytes;
    }

    static bool BitSet(std::uint8_t value, int position) {
        return (value & (1u << position)) != 0;
    }

private:
    // BaseHidItemAttribute.GeneratePrefixInternal + ShortItem.EncodeDataSize.
    std::vector<std::uint8_t> GeneratePrefix(int dataSizeInBytes) const {
        int encodedSize;
        switch (dataSizeInBytes) {
            case 0: encodedSize = 0; break;
            case 1: encodedSize = 1; break;
            case 2: encodedSize = 2; break;
            case 4: encodedSize = 3; break;
            default:
                throw std::runtime_error("Descriptor item has invalid data size");
        }
        std::uint8_t bTag = static_cast<std::uint8_t>(itemTag_ << 4);
        std::uint8_t bType = static_cast<std::uint8_t>(static_cast<int>(itemType_) << 2);
        std::uint8_t bSize = static_cast<std::uint8_t>(encodedSize);
        return { static_cast<std::uint8_t>(bTag | bType | bSize) };
    }
};

// ===========================================================================
// Global items
// ===========================================================================
class UsagePageItem : public ShortItem {
public:
    explicit UsagePageItem(std::uint16_t value) : value_(value) {
        itemType_ = HidConstants::ShortItemTypeKind::Global;
        itemTag_ = static_cast<int>(HidConstants::GlobalItemKind::UsagePage);
    }
protected:
    std::vector<std::uint8_t> GenerateItemData() const override {
        return EncodeToBytesWithTruncation(value_);
    }
private:
    std::uint16_t value_;
};

class LogicalMinimumItem : public ShortItem {
public:
    explicit LogicalMinimumItem(std::int32_t value) : value_(value) {
        itemType_ = HidConstants::ShortItemTypeKind::Global;
        itemTag_ = static_cast<int>(HidConstants::GlobalItemKind::LogicalMinimum);
    }
protected:
    std::vector<std::uint8_t> GenerateItemData() const override {
        return EncodeToBytesWithTruncation(value_);
    }
private:
    std::int32_t value_;
};

class LogicalMaximumItem : public ShortItem {
public:
    explicit LogicalMaximumItem(std::int32_t value) : value_(value) {
        itemType_ = HidConstants::ShortItemTypeKind::Global;
        itemTag_ = static_cast<int>(HidConstants::GlobalItemKind::LogicalMaximum);
    }
protected:
    std::vector<std::uint8_t> GenerateItemData() const override {
        return EncodeToBytesWithTruncation(value_);
    }
private:
    std::int32_t value_;
};

class ReportSizeItem : public ShortItem {
public:
    explicit ReportSizeItem(std::int32_t size) {
        if (size > HidConstants::SizeInBitsMaximum || size < HidConstants::SizeInBitsMinimum) {
            throw std::out_of_range("Invalid ReportSize");
        }
        size_ = static_cast<std::uint32_t>(size);
        itemType_ = HidConstants::ShortItemTypeKind::Global;
        itemTag_ = static_cast<int>(HidConstants::GlobalItemKind::ReportSize);
    }
protected:
    std::vector<std::uint8_t> GenerateItemData() const override {
        return EncodeToBytesWithTruncation(size_);
    }
private:
    std::uint32_t size_;
};

class ReportCountItem : public ShortItem {
public:
    explicit ReportCountItem(std::int32_t count) {
        if (count > HidConstants::ReportCountMaximum || count < HidConstants::ReportCountMinimum) {
            throw std::out_of_range("Invalid ReportCount");
        }
        count_ = static_cast<std::uint32_t>(count);
        itemType_ = HidConstants::ShortItemTypeKind::Global;
        itemTag_ = static_cast<int>(HidConstants::GlobalItemKind::ReportCount);
    }
protected:
    std::vector<std::uint8_t> GenerateItemData() const override {
        return EncodeToBytesWithTruncation(count_);
    }
private:
    std::uint32_t count_;
};

class ReportIdItem : public ShortItem {
public:
    explicit ReportIdItem(std::uint32_t reportId) {
        if (reportId < HidConstants::ReportIdMinimum || reportId > HidConstants::ReportIdMaximum) {
            throw std::out_of_range("Invalid ReportId");
        }
        id_ = reportId;
        itemType_ = HidConstants::ShortItemTypeKind::Global;
        itemTag_ = static_cast<int>(HidConstants::GlobalItemKind::ReportId);
    }
protected:
    std::vector<std::uint8_t> GenerateItemData() const override {
        return EncodeToBytesWithTruncation(id_);
    }
private:
    std::uint32_t id_;
};

// ===========================================================================
// Local items
// ===========================================================================
class UsageItem : public ShortItem {
public:
    UsageItem(std::uint16_t usagePage, std::uint16_t usageId, bool extendedMode)
        : usagePage_(usagePage), usageId_(usageId), isExtended_(extendedMode) {
        itemType_ = HidConstants::ShortItemTypeKind::Local;
        itemTag_ = static_cast<int>(HidConstants::LocalItemKind::Usage);
    }
protected:
    std::vector<std::uint8_t> GenerateItemData() const override {
        if (usageId_ == 0) {
            throw std::runtime_error("UsageId must be set");
        }
        if (isExtended_) {
            // UsageId in low 16 bits, UsagePage in high 16 bits (pg.41).
            return {
                static_cast<std::uint8_t>(usageId_ & 0xFF),
                static_cast<std::uint8_t>((usageId_ >> 8) & 0xFF),
                static_cast<std::uint8_t>(usagePage_ & 0xFF),
                static_cast<std::uint8_t>((usagePage_ >> 8) & 0xFF),
            };
        }
        return EncodeToBytesWithTruncation(usageId_);
    }
    std::uint16_t usagePage_;
    std::uint16_t usageId_;
    bool isExtended_;
};

class UsageMinimumItem : public UsageItem {
public:
    UsageMinimumItem(std::uint16_t usagePage, std::uint16_t usageId, bool extendedMode)
        : UsageItem(usagePage, usageId, extendedMode) {
        itemTag_ = static_cast<int>(HidConstants::LocalItemKind::UsageMinimum);
    }
};

class UsageMaximumItem : public UsageItem {
public:
    UsageMaximumItem(std::uint16_t usagePage, std::uint16_t usageId, bool extendedMode)
        : UsageItem(usagePage, usageId, extendedMode) {
        itemTag_ = static_cast<int>(HidConstants::LocalItemKind::UsageMaximum);
    }
};

// ===========================================================================
// Main items
// ===========================================================================
class CollectionItem : public ShortItem {
public:
    explicit CollectionItem(HidConstants::MainItemCollectionKind kind) : kind_(kind) {
        itemType_ = HidConstants::ShortItemTypeKind::Main;
        itemTag_ = static_cast<int>(HidConstants::MainItemKind::Collection);
    }
protected:
    std::vector<std::uint8_t> GenerateItemData() const override {
        return { static_cast<std::uint8_t>(kind_) };
    }
private:
    HidConstants::MainItemCollectionKind kind_;
};

class EndCollectionItem : public ShortItem {
public:
    EndCollectionItem() {
        itemType_ = HidConstants::ShortItemTypeKind::Main;
        itemTag_ = static_cast<int>(HidConstants::MainItemKind::EndCollection);
    }
protected:
    std::vector<std::uint8_t> GenerateItemData() const override {
        return {};  // EndCollection has no data bytes.
    }
};

// Shared Input/Output main-data bit packing (InputItem/OutputItem.GenerateItemData).
class BaseDataItem : public ShortItem {
public:
    HidConstants::MainDataItemModificationKind    modificationKind = HidConstants::MainDataItemModificationKind::Data;
    HidConstants::MainDataItemGroupingKind        groupingKind     = HidConstants::MainDataItemGroupingKind::Array;
    HidConstants::MainDataItemRelationKind        relationKind     = HidConstants::MainDataItemRelationKind::Absolute;
    HidConstants::MainDataItemWrappingKind        wrappingKind     = HidConstants::MainDataItemWrappingKind::NoWrap;
    HidConstants::MainDataItemLinearityKind       linearityKind    = HidConstants::MainDataItemLinearityKind::Linear;
    HidConstants::MainDataItemPreferenceStateKind preferenceStateKind = HidConstants::MainDataItemPreferenceStateKind::PreferredState;
    HidConstants::MainDataItemMeaningfulDataKind  meaningfulDataKind  = HidConstants::MainDataItemMeaningfulDataKind::NoNullPosition;
    HidConstants::MainDataItemContingentKind      contingentKind   = HidConstants::MainDataItemContingentKind::BitField;

protected:
    // Packs the byte-0 flags shared by Input and Output. Byte-1 (BufferedBytes)
    // handled by callers. Mirrors the reflection loop in *Item.GenerateItemData.
    std::vector<std::uint8_t> GenerateSharedItemData(bool includeVolatility,
                                                     HidConstants::MainDataItemVolatilityKind volatilityKind) const {
        std::uint8_t itemSize = 1;
        if (contingentKind == HidConstants::MainDataItemContingentKind::BufferedBytes) {
            itemSize++;
        }
        std::vector<std::uint8_t> itemBytes(itemSize, 0);

        if (static_cast<int>(modificationKind) > 0)    itemBytes[0] = SetBit(itemBytes[0], 0);  // (0,0)
        if (static_cast<int>(groupingKind) > 0)        itemBytes[0] = SetBit(itemBytes[0], 1);  // (0,1)
        if (static_cast<int>(relationKind) > 0)        itemBytes[0] = SetBit(itemBytes[0], 2);  // (0,2)
        if (static_cast<int>(wrappingKind) > 0)        itemBytes[0] = SetBit(itemBytes[0], 3);  // (0,3)
        if (static_cast<int>(linearityKind) > 0)       itemBytes[0] = SetBit(itemBytes[0], 4);  // (0,4)
        if (static_cast<int>(preferenceStateKind) > 0) itemBytes[0] = SetBit(itemBytes[0], 5);  // (0,5)
        if (static_cast<int>(meaningfulDataKind) > 0)  itemBytes[0] = SetBit(itemBytes[0], 6);  // (0,6)
        if (includeVolatility && static_cast<int>(volatilityKind) > 0)
            itemBytes[0] = SetBit(itemBytes[0], 7);                                              // (0,7) output only
        if (static_cast<int>(contingentKind) > 0)      itemBytes[1] = SetBit(itemBytes[1], 0);  // (1,0)
        return itemBytes;
    }
};

class InputItem : public BaseDataItem {
public:
    InputItem() {
        itemType_ = HidConstants::ShortItemTypeKind::Main;
        itemTag_ = static_cast<int>(HidConstants::MainItemKind::Input);
    }
protected:
    std::vector<std::uint8_t> GenerateItemData() const override {
        // Volatility is NOT valid for Input (HidConstants note); not packed.
        return GenerateSharedItemData(false, HidConstants::MainDataItemVolatilityKind::NonVolatile);
    }
};

class OutputItem : public BaseDataItem {
public:
    HidConstants::MainDataItemVolatilityKind volatilityKind = HidConstants::MainDataItemVolatilityKind::NonVolatile;
    OutputItem() {
        itemType_ = HidConstants::ShortItemTypeKind::Main;
        itemTag_ = static_cast<int>(HidConstants::MainItemKind::Output);
    }
protected:
    std::vector<std::uint8_t> GenerateItemData() const override {
        return GenerateSharedItemData(true, volatilityKind);
    }
};

// ===========================================================================
// Descriptor - ordered list of items -> flat wire bytes.
// ===========================================================================
class Descriptor {
public:
    Descriptor& Add(std::unique_ptr<ShortItem> item) {
        items_.push_back(std::move(item));
        return *this;
    }

    std::vector<std::uint8_t> Generate() const {
        std::vector<std::uint8_t> out;
        for (const auto& item : items_) {
            std::vector<std::uint8_t> bytes = item->WireRepresentation();
            out.insert(out.end(), bytes.begin(), bytes.end());
        }
        return out;
    }

private:
    std::vector<std::unique_ptr<ShortItem>> items_;
};

}  // namespace hid
}  // namespace nsdk

#endif  // NIMBUS_WARATAH_HID_ENGINE_H
