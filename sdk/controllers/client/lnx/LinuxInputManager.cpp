/*
 * NimbusStream SDK — Linux Input Manager Implementation
 * Namespace: nsdk::ctls
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#if defined(__linux__) && !defined(__ANDROID__)

#include "LinuxInputManager.h"
#include <libevdev-1.0/libevdev/libevdev.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/inotify.h>
#include <linux/input.h>
#include <cstring>

namespace nsdk::ctls
{
    LinuxInputManager::LinuxInputManager(ControllerManager::Ptr pManager)
        : m_pManager(pManager)
    {
    }

    LinuxInputManager::~LinuxInputManager() { Shutdown(); }

    void LinuxInputManager::Initialize()
    {
        ScanInputDevices();
        m_InotifyFd = inotify_init1(IN_NONBLOCK);
        if (m_InotifyFd >= 0)
        {
            inotify_add_watch(m_InotifyFd, "/dev/input", IN_CREATE | IN_DELETE);
            m_bRunning.store(true);
            m_HotplugThread = std::thread(&LinuxInputManager::HotplugThreadFunc, this);
        }
    }

    void LinuxInputManager::Shutdown()
    {
        m_bRunning.store(false);
        if (m_HotplugThread.joinable()) m_HotplugThread.join();
        if (m_InotifyFd >= 0) { close(m_InotifyFd); m_InotifyFd = -1; }

        for (auto& m : m_Mice) { m->StopCapture(); m_pManager->RemoveController(m); }
        for (auto& k : m_Keyboards) { k->StopCapture(); m_pManager->RemoveController(k); }
        for (auto& g : m_Gamepads) { g->StopCapture(); m_pManager->RemoveController(g); }
        for (auto& t : m_TouchDevices) { t->StopCapture(); m_pManager->RemoveController(t); }
        m_Mice.clear(); m_Keyboards.clear(); m_Gamepads.clear(); m_TouchDevices.clear();
    }

    void LinuxInputManager::ScanInputDevices()
    {
        DIR* dir = opendir("/dev/input");
        if (!dir) return;
        int gamepadIdx = 0;
        struct dirent* entry;
        while ((entry = readdir(dir)) != nullptr)
        {
            if (strncmp(entry->d_name, "event", 5) != 0) continue;
            std::string path = std::string("/dev/input/") + entry->d_name;

            if (IsMouseDevice(path.c_str()))
            {
                auto dev = std::make_shared<EvdevMouseCapture>(m_pManager, path.c_str());
                m_pManager->AddController(dev);
                dev->StartCapture();
                m_Mice.push_back(dev);
            }
            else if (IsKeyboardDevice(path.c_str()))
            {
                auto dev = std::make_shared<EvdevKeyboardCapture>(m_pManager, path.c_str());
                m_pManager->AddController(dev);
                dev->StartCapture();
                m_Keyboards.push_back(dev);
            }
            else if (IsGamepadDevice(path.c_str()))
            {
                auto dev = std::make_shared<EvdevGamepadCapture>(m_pManager, path.c_str(), gamepadIdx++);
                m_pManager->AddController(dev);
                dev->StartCapture();
                m_Gamepads.push_back(dev);
            }
            else if (IsTouchDevice(path.c_str()))
            {
                auto dev = std::make_shared<EvdevTouchCapture>(m_pManager, path.c_str());
                m_pManager->AddController(dev);
                dev->StartCapture();
                m_TouchDevices.push_back(dev);
            }
        }
        closedir(dir);
    }

    void LinuxInputManager::HotplugThreadFunc()
    {
        char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
        while (m_bRunning.load())
        {
            ssize_t len = read(m_InotifyFd, buf, sizeof(buf));
            if (len > 0)
            {
                // Re-scan on any change; a production implementation would
                // parse inotify_event and add/remove individual devices.
                ScanInputDevices();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
        }
    }

    bool LinuxInputManager::IsMouseDevice(const char* path) const
    {
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) return false;
        struct libevdev* dev = nullptr;
        bool result = false;
        if (libevdev_new_from_fd(fd, &dev) >= 0)
        {
            result = libevdev_has_event_type(dev, EV_REL) &&
                     libevdev_has_event_code(dev, EV_REL, REL_X) &&
                     libevdev_has_event_code(dev, EV_KEY, BTN_LEFT);
            libevdev_free(dev);
        }
        close(fd);
        return result;
    }

    bool LinuxInputManager::IsKeyboardDevice(const char* path) const
    {
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) return false;
        struct libevdev* dev = nullptr;
        bool result = false;
        if (libevdev_new_from_fd(fd, &dev) >= 0)
        {
            result = libevdev_has_event_type(dev, EV_KEY) &&
                     libevdev_has_event_code(dev, EV_KEY, KEY_A) &&
                     !libevdev_has_event_type(dev, EV_REL);
            libevdev_free(dev);
        }
        close(fd);
        return result;
    }

    bool LinuxInputManager::IsGamepadDevice(const char* path) const
    {
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) return false;
        struct libevdev* dev = nullptr;
        bool result = false;
        if (libevdev_new_from_fd(fd, &dev) >= 0)
        {
            result = libevdev_has_event_type(dev, EV_ABS) &&
                     libevdev_has_event_code(dev, EV_ABS, ABS_X) &&
                     libevdev_has_event_code(dev, EV_KEY, BTN_SOUTH);
            libevdev_free(dev);
        }
        close(fd);
        return result;
    }

    bool LinuxInputManager::IsTouchDevice(const char* path) const
    {
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) return false;
        struct libevdev* dev = nullptr;
        bool result = false;
        if (libevdev_new_from_fd(fd, &dev) >= 0)
        {
            result = libevdev_has_event_code(dev, EV_ABS, ABS_MT_SLOT);
            libevdev_free(dev);
        }
        close(fd);
        return result;
    }

} // namespace nsdk::ctls

#endif
