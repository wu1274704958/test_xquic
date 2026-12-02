#include <mqas/context.h>
#include <mqas/io/context.h>
#include "mqas/core/engine_base.h"
#include <iostream>
#include <mqas/core/engine.h>
#include <mqas/core/connect.h>
#include <mqas/core/pb_stream.h>
#include <mqas/comm/locator.h>
#include <mqas/tools/stream/relay_stream.h>
#include <mqas/tools/model/relay_model.h>
#include <mqas/comm/engine.h>

using namespace mqas;



int main(int argc,const char** argv)
{
	Context<core::InitFlags::GLOBAL_SERVER> context;
	io::Context io_cxt;

	comm::locator::inst()->deposit<mqas::tools::relay::relay_model>();

	using RelayEngine = core::sub_engine<core::engine<core::Connect<core::StreamVariant<
		core::StreamVariantPair<1, mqas::tools::RelayStream>>>>>;
	std::vector<std::shared_ptr<RelayEngine>> engines;
	const int config_count = std::max(argc - 1, 1);
	for (int i = 0; i < config_count; ++i) {
		const char* path = argc > 1 ? argv[i + 1] : "conf.txt";
		auto engine = std::make_shared<RelayEngine>(io_cxt);
		try {
			engine->init(path, core::EngineFlags::Server);
			engine->start_recv();
			engine->process_conns();
		} catch (const std::exception& error) {
			std::cerr << "Relay listener configuration failed: " << error.what() << '\n';
			return 1;
		}
		engines.push_back(std::move(engine));
	}

	io_cxt.run_until(IsRunning());
	return 0;
}
