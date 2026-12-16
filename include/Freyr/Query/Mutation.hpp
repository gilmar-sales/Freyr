#pragma once

#include "Freyr/Export.hpp"

#include "Freyr/Core/ComponentManager.hpp"
#include "Freyr/Query/Filter.hpp"
#include "Freyr/Meta/CallableComponents.hpp"
#include "Freyr/Meta/EntityOptionalInvoke.hpp"

#include <functional>
#include <memory>
#include <tuple>

namespace FREYR_NAMESPACE
{
    class MutationAggregator;
    using MutationAction = Action<ArchetypeChunk>;

    /**
     * @brief Pending Mutation entry for deferred execution via MutationAggregator.
     */
    struct PendingMutation
    {
        Filter                               filter;
        std::string                          label;
        std::function<void(ArchetypeChunk&)> run;
        skr::Arc<void>                       actionState;
        std::size_t                          bindingSize = 0;
        void (*bind)(ArchetypeChunk&, void*, void*)      = nullptr;
        void (*applyBound)(void*, std::size_t)           = nullptr;
        void (*markChanged)(ArchetypeChunk&, Tick, std::size_t) = nullptr;
        Tick changeTick                                     = 0;
    };

    class FR_API Mutation
    {
      public:
        /**
         * @brief Constructs a Mutation bound to a ComponentManager and MutationAggregator.
         *
         * @param componentManager  Reference to the scene's component manager
         * @param mutationAggregator   Reference to the scene's mutation aggregator
         */
        explicit Mutation(const skr::Arc<ComponentManager>&   componentManager,
                          const skr::Arc<MutationAggregator>& mutationAggregator);
        virtual ~Mutation();

        /**
         * @brief Assigns a human-readable label for profiling and debugging.
         *
         * @param name  Label string to identify this mutation operation
         * @return Reference to this Mutation for chaining
         *
         * @note When FREYR_PROFILING=ON, the label appears in Perfetto traces.
         */
        Mutation& WithLabel(const std::string_view name)
        {
            mLabel = std::string(name);
            return *this;
        }

        template <typename... Ts>
            requires(IsComponent<Ts> and ...)
        Mutation& Excluding()
        {
            mFilter.Excluding<Ts...>();
            return *this;
        }

        Mutation& IncludingDisabled()
        {
            mFilter.IncludingDisabled();
            return *this;
        }

        Mutation& IncludingPrefabs()
        {
            mFilter.IncludingPrefabs();
            return *this;
        }

        template <typename... Ts>
            requires(IsComponent<Ts> and ...)
        Mutation& Changed()
        {
            mFilter.Changed<Ts...>();
            return *this;
        }

        template <typename... Ts>
            requires(IsComponent<Ts> and ...)
        Mutation& Added()
        {
            mFilter.Added<Ts...>();
            return *this;
        }

        template <typename... Ts>
            requires(IsComponent<Ts> and ...)
        Mutation& Removed()
        {
            mFilter.Removed<Ts...>();
            return *this;
        }

        /**
         * @brief Iterates over matching entities, deducing component types from the callable.
         *
         * Component types are inferred via C++26 reflection from the callable parameters.
         * An optional leading Entity must be typed (not auto); remaining parameters must be
         * concrete component types.
         */
        template <typename F>
        Mutation& Each(F&& action)
        {
            return EachFromTuple(std::forward<F>(action),
                                 typename meta::components_tuple_t<std::decay_t<F>> {});
        }

        /**
         * @brief Iterates asynchronously, deducing component types from the callable.
         *
         * Same signature rules as Each.
         */
        template <typename F>
        Mutation& EachAsync(F&& action)
        {
            return EachAsyncFromTuple(std::forward<F>(action),
                                      typename meta::components_tuple_t<std::decay_t<F>> {});
        }

      protected:
        template <typename F, typename... Ts>
            requires(IsComponent<Ts> and ...)
        Mutation& EachFromTuple(F&& action, std::tuple<Ts...>)
        {
            All<Ts...>();
            auto label = mLabel.empty() ? std::string(refl::type_name<std::decay_t<F>>()) : mLabel;
            const auto tick = mComponentManager->CurrentTick();
            mAction         = [action = std::forward<F>(action), label = std::move(label),
                       tick](ArchetypeChunk& chunk) {
                chunk.ForEach<Ts...>(label.c_str(), action);
                const auto count = chunk.Count();
                for (std::size_t i = 0; i < count; ++i)
                    chunk.MarkComponentsChanged<Ts...>(chunk.GetEntityAt(i), tick);
            };

            Run();

            return *this;
        }

        template <typename F, typename... Ts>
            requires(IsComponent<Ts> and ...)
        Mutation& EachAsyncFromTuple(F&& action, std::tuple<Ts...>)
        {
            All<Ts...>();

            static_assert(meta::callback_invocable_v<F, Ts...>,
                          "Callback must accept either (Entity, Ts...) or (Ts...)");

            using ActionType = std::decay_t<F>;
            auto actionCopy  = ActionType(std::forward<F>(action));
            auto label = mLabel.empty() ? std::string(refl::type_name<std::decay_t<F>>()) : mLabel;
            const auto tick = mComponentManager->CurrentTick();

            struct ActionState
            {
                ActionType action;
            };

            struct Binding
            {
                ActionState*       actionState = nullptr;
                const Entity*      entities    = nullptr;
                std::tuple<Ts*...> components {};
            };

            auto actionState = skr::MakeArc<ActionState>(ActionState { actionCopy });

            Schedule(PendingMutation {
                .filter = mFilter,
                .label  = std::move(label),
                .run =
                    [actionCopy, tick](ArchetypeChunk& chunk) {
                        const auto count = chunk.Count();
                        if (count == 0)
                            return;

                        const auto* entities   = chunk.GetEntitiesData();
                        auto        components = std::make_tuple(&chunk.GetComponentAt<Ts>(0)...);

                        for (std::size_t index = 0; index < count; ++index)
                        {
                            meta::invoke_at_component_pointers(
                                actionCopy,
                                entities[index],
                                index,
                                components);
                            chunk.MarkComponentsChanged<Ts...>(entities[index], tick);
                        }
                    },
                .actionState = actionState,
                .bindingSize = sizeof(Binding),
                .bind =
                    [](ArchetypeChunk& chunk, void* rawActionState, void* rawBinding) {
                        new (rawBinding) Binding {
                            .actionState = static_cast<ActionState*>(rawActionState),
                            .entities    = chunk.GetEntitiesData(),
                            .components  = std::make_tuple(&chunk.GetComponentAt<Ts>(0)...),
                        };
                    },
                .applyBound =
                    [](void* rawBinding, std::size_t index) {
                        auto* binding = static_cast<Binding*>(rawBinding);
                        meta::invoke_at_component_pointers(
                            binding->actionState->action,
                            binding->entities[index],
                            index,
                            binding->components);
                    },
                .markChanged =
                    [](ArchetypeChunk& chunk, Tick tick, std::size_t index) {
                        chunk.MarkComponentsChanged<Ts...>(chunk.GetEntityAt(index), tick);
                    },
                .changeTick = tick,
            });

            return *this;
        }

        void Run();

        void Schedule(PendingMutation&& pendingMutation);

        /**
         * @brief Sets the component inclusion filter for the Mutation.
         *
         * @tparam Ts  Component types that matching entities must have (all must satisfy
         * IsComponent)
         * @return Reference to this Mutation for chaining
         *
         * @note This is typically called implicitly by terminal Mutation operations.
         *       Multiple calls replace the previous inclusion filter.
         */
        template <typename... Ts>
            requires(IsComponent<Ts> and ...)
        Mutation& All()
        {
            mFilter.Including<Ts...>();
            return *this;
        }

      private:
        skr::Arc<ComponentManager>   mComponentManager;
        skr::Arc<MutationAggregator> mMutationAggregator;

        std::string    mLabel;
        Filter         mFilter;
        MutationAction mAction;
    };

} // namespace FREYR_NAMESPACE
