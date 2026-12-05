// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.

#pragma once


#include "tlDraw/Shape.h"

#include <tlCore/Time.h>

#include <memory>
#include <vector>

namespace tl
{
    namespace draw
    {

        class Annotation
        {
        public:

            struct Edit
            {
                std::shared_ptr<Shape> before;  // null => shape was added
                std::shared_ptr<Shape> after;   // the shape in `shapes` after this edit
            };
            struct Swap
            {
                // shape that left `shapes` (may be null)
                std::shared_ptr<Shape> from;
                // shape that took its place (may be null)
                std::shared_ptr<Shape> to;
            };


            Annotation() {};
            Annotation(const OTIO_NS::RationalTime& frame, const bool allFrames);
            ~Annotation();

            //! Returns true if the current canvas will be empty.
            bool empty() const;

            void push_back(const std::shared_ptr< Shape >&);

            //! Record that `current` (already in `shapes`) was modified.
            //! `before` must be a clone() taken before the edit started.
            void commitModify(const std::shared_ptr<Shape>& current,
                              const std::shared_ptr<Shape>& before);

            std::shared_ptr< Shape > lastShape() const;

            //! Remove shape without keeping it in the undo buffer.
            //! Used for laser shapes.
            void remove(const std::shared_ptr< Shape >&);

            Swap undo();
            Swap redo();

            bool hasUndo() const;
            bool hasRedo() const;

        public:
            OTIO_NS::RationalTime time = time::invalidTime;
            std::vector<std::shared_ptr<Shape>> shapes;
            std::vector<Edit> undo_edits;
            std::vector<Edit> redo_edits;      // replaces undo_shapes
            bool allFrames = false;
        };

        void to_json(nlohmann::json& json, const Annotation& value);
        void from_json(const nlohmann::json& json, Annotation& value);

        std::shared_ptr< Annotation >
        messageToAnnotation(const nlohmann::json& m);

    } // namespace draw

} // namespace tl
