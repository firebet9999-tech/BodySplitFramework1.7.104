#pragma once

// [EXTRA] keeps the last lines of the plugin log in memory so the tester page can show them in game.
namespace BSF
{
	class LogBuffer : public spdlog::sinks::base_sink<std::mutex>
	{
	public:
		static std::shared_ptr<LogBuffer> Get()
		{
			static auto s = std::make_shared<LogBuffer>();
			return s;
		}

		std::vector<std::string> Snapshot()
		{
			std::lock_guard lk(_copyLock);
			return { _lines.begin(), _lines.end() };
		}

		void Clear()
		{
			std::lock_guard lk(_copyLock);
			_lines.clear();
		}

	protected:
		void sink_it_(const spdlog::details::log_msg& a_msg) override
		{
			spdlog::memory_buf_t buf;
			formatter_->format(a_msg, buf);
			std::string line(buf.data(), buf.size());
			while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) {
				line.pop_back();
			}
			std::lock_guard lk(_copyLock);
			_lines.push_back(std::move(line));
			while (_lines.size() > 300) {
				_lines.pop_front();
			}
		}
		void flush_() override {}

	private:
		std::mutex _copyLock;
		std::deque<std::string> _lines;
	};
}
