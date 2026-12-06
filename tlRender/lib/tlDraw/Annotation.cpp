// SPDX-License-Identifier: BSD-3-Clause
// mrv2
// Copyright Contributors to the mrv2 Project. All rights reserved.


#include "Annotation.h"

#include <algorithm>

namespace tl
{
    namespace draw
    {
        using namespace tl;

        Annotation::Annotation(
            const OTIO_NS::RationalTime& inTime, const bool inAllFrames)
        {
            time = inTime;
            allFrames = inAllFrames;
        }

        Annotation::~Annotation() {}

        bool Annotation::empty() const
        {
            return shapes.empty();
        }

        void Annotation::push_back(const std::shared_ptr< Shape >& shape)
        {
            shapes.push_back(shape);
            undo_edits.push_back({nullptr, shape});
            redo_edits.clear();
        }

        void Annotation::remove(const std::shared_ptr< Shape >& shape)
        {
            auto it = std::find(shapes.begin(), shapes.end(), shape);
            if (it != shapes.end())
                shapes.erase(it);

            // Removed without undo: drop any history that refers to it.
            auto refers = [&](const Edit& e)
                { return e.after == shape || e.before == shape; };
            undo_edits.erase(std::remove_if(undo_edits.begin(), undo_edits.end(), refers),
                             undo_edits.end());
        }

        bool Annotation::removeShape(const std::shared_ptr<Shape>& shape)
        {
            auto it = std::find(shapes.begin(), shapes.end(), shape);
            if (it == shapes.end())
                return false;

            const size_t index = std::distance(shapes.begin(), it);
            shapes.erase(it);

            undo_edits.push_back({shape, nullptr, index});
            redo_edits.clear();
            return true;
        }

        void Annotation::commitModify(const std::shared_ptr<Shape>& current,
                                      const std::shared_ptr<Shape>& before)
        {
            if (!current || !before ||
                std::find(shapes.begin(), shapes.end(), current) == shapes.end())
                return;

            // An earlier edit that left `current` as its result must now point at
            // the snapshot, because `before` *is* that earlier state. This keeps
            // chained undos of the same shape working after pointers are swapped.
            for (auto& e : undo_edits)
                if (e.after == current)
                    e.after = before;

            undo_edits.push_back({before, current});
            redo_edits.clear();
        }

        std::shared_ptr< Shape > Annotation::lastShape() const
        {
            if (shapes.empty())
                return nullptr;
            return shapes.back();
        }

        Annotation::Swap Annotation::undo()
        {
            if (!undo_edits.empty())
            {
                Edit e = undo_edits.back();
                undo_edits.pop_back();
                Swap swap;
                if (!e.after)
                {
                    // Removal: put the shape back where it was.
                    const size_t index = std::min(e.index, shapes.size());
                    shapes.insert(shapes.begin() + index, e.before);
                    swap.to = e.before;
                }
                else
                {
                    auto it = std::find(shapes.begin(), shapes.end(), e.after);
                    if (it != shapes.end())
                    {
                        swap.from = e.after;
                        if (e.before) { *it = e.before; swap.to = e.before; }  // modify
                        else          { shapes.erase(it); }                     // add
                    }
                }
                redo_edits.push_back(e);
                return swap;
            }
            // Legacy: no history.
            if (shapes.empty())
                return {};
            Swap swap{shapes.back(), nullptr};
            redo_edits.push_back({nullptr, shapes.back()});
            shapes.pop_back();
            return swap;
        }

        Annotation::Swap Annotation::redo()
        {
            if (redo_edits.empty())
                return {};
            Edit e = redo_edits.back();
            redo_edits.pop_back();
            Swap swap;
            if (!e.after)
            {
                // Removal: remove it again.
                auto it = std::find(shapes.begin(), shapes.end(), e.before);
                if (it != shapes.end())
                {
                    shapes.erase(it);
                    swap.from = e.before;
                }
            }
            else if (e.before)
            {
                auto it = std::find(shapes.begin(), shapes.end(), e.before);
                if (it != shapes.end())
                {
                    *it = e.after;
                    swap = {e.before, e.after};
                }
            }
            else
            {
                shapes.push_back(e.after);
                swap.to = e.after;
            }
            undo_edits.push_back(e);
            return swap;
        }

        bool Annotation::hasUndo() const
        {
            return !undo_edits.empty() || !shapes.empty();
        }

        bool Annotation::hasRedo() const
        {
            return !redo_edits.empty();
        }

        std::shared_ptr< Annotation >
        messageToAnnotation(const nlohmann::json& json)
        {
            auto annotation = std::make_shared< Annotation >();
            json.get_to(*annotation.get());
            return annotation;
        }

    } // namespace draw
} // namespace tl
