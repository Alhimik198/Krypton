#pragma once

namespace Krypton::Runtime
{
	class BaseFormManager
	{
	public:
		using CompletionFn = std::function<void(bool a_success, const std::string& a_message)>;

		static void ApplyBaseFormAsync(
			RE::ObjectRefHandle a_handle,
			RE::FormID          a_newBaseID,
			CompletionFn        a_onComplete = nullptr);
	};
}
