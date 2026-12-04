#pragma once

#include <mqas/macro.h>

namespace mqas::io::detail
{
	class TickQueue;

	enum class TickPriority { ApplyWantWrite, ProcessConnections };

	// The task's owner also owns its queue node. All operations run on the I/O thread.
	class MQAS_EXTERN TickTask
	{
	public:
		using Callback = void (*)(void*);
		TickTask(TickPriority priority, void* owner, Callback callback) noexcept
			: priority_(priority), owner_(owner), callback_(callback) {}
		~TickTask() { cancel(); }
		TickTask(const TickTask&) = delete;
		TickTask& operator=(const TickTask&) = delete;

		void cancel() noexcept;

	private:
		friend class TickQueue;
		struct List
		{
			TickTask* head = nullptr;
			TickTask** tail = &head;
		};

		TickPriority priority_;
		void* owner_;
		Callback callback_;
		List* list_ = nullptr;
		TickTask** previous_link_ = nullptr;
		TickTask* next_ = nullptr;
	};
}
