/*
 * SPDX-FileCopyrightText: 2021 Daniel Vrátil <dvratil@kde.org>
 * SPDX-FileCopyrightText: 2022 Claudio Cambra <claudio.cambra@kde.org>
 *
 * SPDX-License-Identifier: LGPL-2.1-only
 * SPDX-License-Identifier: LGPL-3.0-only
 * SPDX-License-Identifier: LicenseRef-KDE-Accepted-LGPL
 */

#include "phonenumber.h"

#include "fieldmetadata.h"
#include "peopleservice.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QSharedData>

#include <KContacts/PhoneNumber>

#include <algorithm>

namespace KGAPI2::People
{
class PhoneNumber::Private : public QSharedData
{
public:
    explicit Private() = default;
    Private(const Private &) = default;
    Private(Private &&) noexcept = delete;
    Private &operator=(const Private &) = delete;
    Private &operator=(Private &&) noexcept = delete;
    ~Private() = default;

    bool operator==(const Private &other) const
    {
        return value == other.value && formattedType == other.formattedType && canonicalForm == other.canonicalForm && type == other.type
            && metadata == other.metadata;
    }

    bool operator!=(const Private &other) const
    {
        return !(*this == other);
    }

    QString value{};
    QString formattedType{};
    QString canonicalForm{};
    QString type{};
    FieldMetadata metadata{};
};

PhoneNumber::PhoneNumber()
    : d(new Private)
{
}

PhoneNumber::PhoneNumber(const PhoneNumber &) = default;
PhoneNumber::PhoneNumber(PhoneNumber &&) noexcept = default;
PhoneNumber &PhoneNumber::operator=(const PhoneNumber &) = default;
PhoneNumber &PhoneNumber::operator=(PhoneNumber &&) noexcept = default;
PhoneNumber::~PhoneNumber() = default;

bool PhoneNumber::operator==(const PhoneNumber &other) const
{
    return *d == *other.d;
}

bool PhoneNumber::operator!=(const PhoneNumber &other) const
{
    return !(*this == other);
}

QString PhoneNumber::value() const
{
    return d->value;
}

void PhoneNumber::setValue(const QString &value)
{
    d->value = value;
}
QString PhoneNumber::formattedType() const
{
    return d->formattedType;
}
QString PhoneNumber::canonicalForm() const
{
    return d->canonicalForm;
}
QString PhoneNumber::type() const
{
    return d->type;
}

void PhoneNumber::setType(const QString &value)
{
    d->type = value;
}
FieldMetadata PhoneNumber::metadata() const
{
    return d->metadata;
}

void PhoneNumber::setMetadata(const FieldMetadata &value)
{
    d->metadata = value;
}

PhoneNumber PhoneNumber::fromJSON(const QJsonObject &obj)
{
    PhoneNumber phoneNumber;

    if(!obj.isEmpty()) {
        const auto metadata = obj.value(QStringLiteral("metadata")).toObject();
        phoneNumber.d->metadata = FieldMetadata::fromJSON(metadata);
        phoneNumber.d->value = obj.value(QStringLiteral("value")).toString();
        phoneNumber.d->canonicalForm = obj.value(QStringLiteral("canonicalForm")).toString();
        phoneNumber.d->type = obj.value(QStringLiteral("type")).toString();
        phoneNumber.d->formattedType = obj.value(QStringLiteral("formattedType")).toString();
    }

    return phoneNumber;
}

QList<PhoneNumber> PhoneNumber::fromJSONArray(const QJsonArray &data)
{
    QList<PhoneNumber> phoneNumbers;

    for(const auto &phoneNumber : data) {
        if(phoneNumber.isObject()) {
            const auto objectifiedPhoneNumber = phoneNumber.toObject();
            phoneNumbers.append(fromJSON(objectifiedPhoneNumber));
        }
    }

    return phoneNumbers;
}

QJsonValue PhoneNumber::toJSON() const
{
    QJsonObject obj;

    PeopleUtils::addValueToJsonObjectIfValid(obj, "value", d->value);
    // Output only -> PeopleUtils::addValueToJsonObjectIfValid(obj, "formattedType", d->formattedType);
    // Output only -> PeopleUtils::addValueToJsonObjectIfValid(obj, "canonicalForm", d->canonicalForm);
    PeopleUtils::addValueToJsonObjectIfValid(obj, "type", d->type);
    // Skip, field metadata is only useful for receiving -> PeopleUtils::addValueToJsonObjectIfValid(obj, "metadata", d->metadata.toJSON());
    return obj;
}

namespace
{
using Phone = KContacts::PhoneNumber;
// Match the most specific combination before individual flags such as Work or Pref.
constexpr struct {
    QLatin1StringView label;
    Phone::Type flags;
} phoneTypes[] = {
    {QLatin1StringView("workMobile"), Phone::Work | Phone::Cell},
    {QLatin1StringView("workPager"), Phone::Work | Phone::Pager},
    {QLatin1StringView("workFax"), Phone::Work | Phone::Fax},
    {QLatin1StringView("homeFax"), Phone::Home | Phone::Fax},
    {QLatin1StringView("otherFax"), Phone::Fax},
    {QLatin1StringView("mobile"), Phone::Cell},
    {QLatin1StringView("pager"), Phone::Pager},
    {QLatin1StringView("home"), Phone::Home},
    {QLatin1StringView("work"), Phone::Work},
    {QLatin1StringView("other"), Phone::Undefined},
    {QLatin1StringView("main"), Phone::Pref},
    {QLatin1StringView("googleVoice"), Phone::Voice},
};
}

PhoneNumber PhoneNumber::fromKContactsPhoneNumber(const KContacts::PhoneNumber &phoneNumber)
{
    PhoneNumber convertedPhoneNumber;
    convertedPhoneNumber.setValue(phoneNumber.number());
    for (const auto &entry : phoneTypes) {
        if (phoneNumber.type().testFlags(entry.flags)) {
            convertedPhoneNumber.setType(entry.label.toString());
            return convertedPhoneNumber;
        }
    }
    convertedPhoneNumber.setType(QStringLiteral("other"));
    return convertedPhoneNumber;
}

QList<PhoneNumber> PhoneNumber::fromKContactsPhoneNumberList(const QList<KContacts::PhoneNumber> &phoneNumberList)
{
    QList<PhoneNumber> convertedPhoneNumbers;
    std::transform(phoneNumberList.cbegin(),
                   phoneNumberList.cend(),
                   std::back_inserter(convertedPhoneNumbers),
                   [](const KContacts::PhoneNumber &phoneNumber) {
                       return PhoneNumber::fromKContactsPhoneNumber(phoneNumber);
                   });
    return convertedPhoneNumbers;
}

KContacts::PhoneNumber PhoneNumber::toKContactsPhoneNumber() const
{
    Phone::Type flags = Phone::Undefined;
    for (const auto &entry : phoneTypes) {
        if (type().compare(entry.label, Qt::CaseInsensitive) == 0) {
            flags = entry.flags;
            break;
        }
    }
    if (metadata().primary()) {
        flags |= Phone::Pref;
    }
    return Phone(value(), flags);
}

} // namespace KGAPI2::People
