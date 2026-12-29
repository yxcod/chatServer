// ChatServer.cpp : 此文件包含 "main" 函数。程序执行将在此处开始并结束。

#include "NodePlan.h"
#include "DatabaseConnectionPool.h"
#include <trantor/net/EventLoopThread.h>
#include <iostream>
#include "Logger.h"
#include "AdminService.h"
#include "CrashHandler.h"
#include "UserController.h"
#include "FilesController.h"
#include"ChatControl.h"
#include"ChatManageController.h"
#include"FriendController.h"
#include"GroupController.h"
#include "MomentController.h"
#include "MerchantReviewController.h"
#include "UserSpaceController.h"
#include "UserBlockController.h"
#include "GroupResourceController.h"
#include "GameHistoryController.h"
#include "UserLocationController.h"
#include "VoiceTranscriptionController.h"
#include <cstdlib>
using namespace drogon;


int main(int argc, char** argv)
{
    try {
        cluster::load();
        if (argc == 2 && std::string(argv[1]) == "--check-nodes") {
            const auto& p = cluster::plan;
            if (p.local.ip=="0.0.0.0") throw std::runtime_error("Supply an explicit topology for Caddy");
            std::cout << p.caddy();
            return EXIT_SUCCESS;
        }
        cluster::prepare();
    } catch (const std::exception& e) {
        std::cerr << e.what() << std::endl;
        return EXIT_FAILURE;
    }
    const auto logDirectory = CrashHandler::defaultLogDirectory();
    CrashHandler::install(logDirectory);
    Logger::GetInstance().initLogging(logDirectory.u8string());
    Logger::GetInstance().info("ChatServer process starting");

    try
    {
        if (cluster::plan.core || cluster::plan.media) {
            Logger::GetInstance().initMysSql();
            Logger::GetInstance().info("Database connection pool initialized");
            if (cluster::plan.splitGame() || cluster::plan.splitMedia()) {
                if (!DatabaseConnectionPool::instance().ownsRoles(true))
                    throw std::runtime_error("Duplicate core or media node");
                static trantor::EventLoopThread watchdog("ownership");
                watchdog.run();
                watchdog.getLoop()->runEvery(5.0, [] {
                    try {
                        if (DatabaseConnectionPool::instance().ownsRoles(false)) return;
                    } catch (...) {}
                    std::cerr << "Lost database role lease; stopping node" << std::endl;
                    std::_Exit(EXIT_FAILURE);
                });
            }
            consoleapp::install();
        }
        Logger::GetInstance().initService();
        Logger::GetInstance().info("ChatServer stopped normally");
        return EXIT_SUCCESS;
    }
    catch (const std::exception& e)
    {
        const std::string reason = std::string("fatal exception in main: ") + e.what();
        Logger::GetInstance().error(reason);
        CrashHandler::recordFatalError(reason);
    }
    catch (...)
    {
        const std::string reason = "unknown fatal exception in main";
        Logger::GetInstance().error(reason);
        CrashHandler::recordFatalError(reason);
    }
    return EXIT_FAILURE;
}
