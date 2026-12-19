// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2021-2024 Darby Johnston
// All rights reserved.

#pragma once

#include "IItem.h"

#include <opentimelineio/gap.h>

namespace tl
{
    namespace timelineui
    {
        //! Base class for clips, gaps, and other items.
        class IBasicItem : public IItem
        {
        protected:
            void _init(
                const std::string& label, ui::ColorRole,
                const std::string& objectName,
                const OTIO_NS::SerializableObject::Retainer<OTIO_NS::Item>&,
                double scale, const ItemOptions&, const DisplayOptions&,
                const std::shared_ptr<ItemData>&,
                const std::shared_ptr<system::Context>&,
                const std::shared_ptr<IWidget>& parent = nullptr);

            IBasicItem();

        public:
            virtual ~IBasicItem() = 0;

            std::string getLabel() const;

            //! Set the new duration preview on a trim or roll.
            void setDurationPreview(const OTIO_NS::RationalTime&);

            //! Set the new slip preview value.
            void setSlipPreview(const OTIO_NS::RationalTime&);

            void setDisplayOptions(const DisplayOptions&) override;

            void sizeHintEvent(const ui::SizeHintEvent&) override;
            void clipEvent(const math::Box2i&, bool) override;
            void drawEvent(const math::Box2i&, const ui::DrawEvent&) override;

            const OTIO_NS::Item* getOtioItem() const;

        protected:
            int _getMargin() const;
            int _getLineHeight() const;
            int _getEffectsHeight() const;
            math::Box2i _getInsideGeometry() const;

            void _timeUnitsUpdate() override;

        private:
            void _textUpdate();

            TLRENDER_PRIVATE();
        };
    } // namespace timelineui
} // namespace tl
