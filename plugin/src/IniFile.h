#pragma once

// Small INI reader shared by Settings and the organ definitions.
namespace BSF
{
	inline std::string Trim(const std::string& a_s)
	{
		const auto b = a_s.find_first_not_of(" \t\r\n\"");
		if (b == std::string::npos) {
			return {};
		}
		const auto e = a_s.find_last_not_of(" \t\r\n\"");
		return a_s.substr(b, e - b + 1);
	}

	inline std::vector<std::string> SplitList(const std::string& a_s, bool a_lower)
	{
		std::vector<std::string> out;
		std::stringstream ss(a_s);
		std::string item;
		while (std::getline(ss, item, ',')) {
			item = Trim(item);
			if (!item.empty()) {
				out.push_back(a_lower ? ToLower(item) : item);
			}
		}
		return out;
	}

	class Ini
	{
	public:
		explicit Ini(const std::filesystem::path& a_path)
		{
			std::ifstream f(a_path);
			if (!f) {
				return;
			}
			std::string line, section;
			while (std::getline(f, line)) {
				auto t = Trim(line);
				if (t.empty() || t[0] == ';' || t[0] == '#') {
					continue;
				}
				if (t.front() == '[' && t.back() == ']') {
					section = ToLower(Trim(t.substr(1, t.size() - 2)));
					_sections.push_back(section);
					continue;
				}
				const auto eq = t.find('=');
				if (eq == std::string::npos) {
					continue;
				}
				auto value = t.substr(eq + 1);
				if (const auto c = value.find(" ;"); c != std::string::npos) {  // inline comment
					value = value.substr(0, c);
				}
				_values[section + "." + ToLower(Trim(t.substr(0, eq)))] = Trim(value);
			}
			_loaded = true;
		}

		bool Loaded() const { return _loaded; }
		const std::vector<std::string>& Sections() const { return _sections; }  // lower-case, file order

		void Get(const std::string& a_key, bool& a_out) const
		{
			if (auto v = Find(a_key)) {
				const auto l = ToLower(*v);
				a_out = (l == "1" || l == "true" || l == "yes" || l == "on");
			}
		}
		void Get(const std::string& a_key, float& a_out) const
		{
			if (auto v = Find(a_key)) {
				try { a_out = std::stof(*v); } catch (...) {}
			}
		}
		void Get(const std::string& a_key, int& a_out) const
		{
			if (auto v = Find(a_key)) {
				try { a_out = std::stoi(*v, nullptr, 0); } catch (...) {}
			}
		}
		void Get(const std::string& a_key, std::uint32_t& a_out) const
		{
			if (auto v = Find(a_key)) {
				try { a_out = static_cast<std::uint32_t>(std::stoul(*v, nullptr, 0)); } catch (...) {}
			}
		}
		void Get(const std::string& a_key, std::string& a_out) const
		{
			if (auto v = Find(a_key)) {
				a_out = *v;
			}
		}
		void GetList(const std::string& a_key, std::vector<std::string>& a_out, bool a_lower) const
		{
			if (auto v = Find(a_key)) {
				a_out = SplitList(*v, a_lower);
			}
		}
		void GetIntList(const std::string& a_key, std::vector<int>& a_out) const
		{
			if (auto v = Find(a_key)) {
				a_out.clear();
				for (auto& s : SplitList(*v, false)) {
					try { a_out.push_back(std::stoi(s)); } catch (...) {}
				}
			}
		}

	private:
		const std::string* Find(const std::string& a_key) const
		{
			auto it = _values.find(ToLower(a_key));
			return it != _values.end() ? &it->second : nullptr;
		}

		std::unordered_map<std::string, std::string> _values;
		std::vector<std::string> _sections;
		bool _loaded{ false };
	};
}
