#include <mqas/io/context.h>
#include <mqas/io/idle.h>
#include <mqas/io/exception.h>
#include <array>
#include <memory>
#include <mqas/io/timer.h>
#include <mqas/io/udp.h>
namespace mqas::io::detail
{
	void TickTask::cancel() noexcept
	{
		if (!list_) return;
		*previous_link_ = next_;
		if (next_)
			next_->previous_link_ = previous_link_;
		else
			list_->tail = previous_link_;
		list_ = nullptr;
		previous_link_ = nullptr;
		next_ = nullptr;
	}

	class TickQueue
	{
	public:
		explicit TickQueue(uv_loop_t* loop)
		{
			auto check = std::make_unique<uv_check_t>();
			auto idle = std::make_unique<uv_idle_t>();
			if (const int rc = uv_check_init(loop, check.get()); rc < 0)
				throw Exception(rc);
			check_ = check.release();
			if (const int rc = uv_idle_init(loop, idle.get()); rc < 0)
			{
				close_handle(check_);
				throw Exception(rc);
			}
			idle_ = idle.release();
			check_->data = this;
		}

		~TickQueue()
		{
			for (auto& batch : batches_)
				for (auto& list : batch)
					while (list.head)
						list.head->cancel();
			uv_check_stop(check_);
			uv_idle_stop(idle_);
			close_handle(check_);
			close_handle(idle_);
		}

		void push(TickTask& task)
		{
			// Write interest can make an engine runnable before the engine phase starts.
			auto& batch = applying_writes_ && task.priority_ == TickPriority::ProcessConnections
				? batches_[pending_ ^ 1] : batches_[pending_];
			auto& list = batch[static_cast<size_t>(task.priority_)];
			if (task.list_) return;
			task.list_ = &list;
			task.previous_link_ = list.tail;
			*list.tail = &task;
			list.tail = &task.next_;
			if (!uv_is_active(reinterpret_cast<uv_handle_t*>(check_)))
			{
				uv_check_start(check_, [](uv_check_t* handle) {
					static_cast<TickQueue*>(handle->data)->run();
				});
				// Pending work must reach the check phase even without I/O.
				uv_idle_start(idle_, [](uv_idle_t*) {});
			}
		}

	private:
		template<class Handle>
		static void close_handle(Handle* handle)
		{
			uv_close(reinterpret_cast<uv_handle_t*>(handle), [](uv_handle_t* closing) {
				delete reinterpret_cast<Handle*>(closing);
			});
		}

		static void drain(TickTask::List& list)
		{
			while (auto* task = list.head)
			{
				task->cancel();
				task->callback_(task->owner_);
			}
		}

		void run()
		{
			if (running_) return;
			running_ = true;
			auto& batch = batches_[pending_];
			pending_ ^= 1;
			applying_writes_ = true;
			drain(batch[static_cast<size_t>(TickPriority::ApplyWantWrite)]);
			applying_writes_ = false;
			drain(batch[static_cast<size_t>(TickPriority::ProcessConnections)]);
			running_ = false;

			const auto& pending = batches_[pending_];
			if (!pending[0].head && !pending[1].head)
			{
				uv_idle_stop(idle_);
				uv_check_stop(check_);
			}
		}

		std::array<TickTask::List, 2> batches_[2]{};
		unsigned pending_ = 0;
		bool running_ = false;
		bool applying_writes_ = false;
		uv_check_t* check_;
		uv_idle_t* idle_;
	};
}

namespace mqas::io
{
	Context::Context()
	{
		loop = std::make_shared<uv_loop_t>();
		::uv_loop_init(loop.get());
	}

	Context::~Context()
	{
		delete_hold_handle_ptr<Idle,Timer,UdpSocket>();
		if (tick_queue_)
		{
			tick_queue_.reset();
			// Finish closing the scheduler and the handles owned by this context.
			::uv_run(loop.get(), UV_RUN_NOWAIT);
		}
		close_loop();
	}

	void Context::close_loop()
	{
		if (!loop) return;
		if (tick_queue_ && !::uv_loop_alive(loop.get()))
		{
			tick_queue_.reset();
			::uv_run(loop.get(), UV_RUN_NOWAIT);
		}
		if (::uv_loop_close(loop.get()) == 0)
			loop.reset();
	}

	void Context::queue_tick(detail::TickTask& task)
	{
		if (!tick_queue_)
			tick_queue_ = std::make_unique<detail::TickQueue>(loop.get());
		tick_queue_->push(task);
	}

	void Context::run(RunMode mode) const
	{
		if(loop)
			::uv_run(loop.get(),static_cast<uv_run_mode>(mode));
	}

	void Context::run_until(std::atomic_bool& v) 
	{
		if (loop)
		{
			Context& cxt = *this;
			auto idle = make_handle<io::Idle>();
			idle->start([&](io::Idle* self)
			{
				if (!v)
					cxt.stop();
			});
			::uv_run(loop.get(), uv_run_mode::UV_RUN_DEFAULT);
		}
	}

	void Context::stop() const
	{
		if (loop)
			::uv_stop(loop.get());
	}

	std::shared_ptr<uv_loop_t> Context::get_loop() const 
	{
		return loop;
	}
}
