import { lazy } from "react";

const NSPanelsIndexView = lazy(() => import("./components/IndexPage/NSPanelsView"));
const NSPanelToastContainer = lazy(() => import("./components/NSPanelToastContainer"));
const InitialSetup = lazy(() => import("./components/InitialSetup/InitialSetup"));
const NSPanelSideBar = lazy(() => import("./components/NSPanelPage/Sidebar"));
const NSPanelWarnings = lazy(() => import("./components/NSPanelPage/Warnings"));
const NSPanelRoomLink = lazy(() => import("./components/NSPanelPage/RoomLink"));
const NSPanelLogs = lazy(() => import("./components/NSPanelPage/Logs"));
const RoomPage = lazy(() => import("./components/RoomPage/RoomPage"));
const SettingsPage = lazy(() => import("./components/SettingsPage/SettingsPage"));
const HomeAssistantSyncPage = lazy(() => import("./components/HomeAssistantSyncPage/HomeAssistantSyncPage"));
const RoomsView = lazy(() => import("./components/RoomsPage/RoomsView"));

const componentMap = {
  NSPanelsIndexView,
  NSPanelToastContainer,
  InitialSetup,
  NSPanelSideBar,
  NSPanelWarnings,
  NSPanelRoomLink,
  NSPanelLogs,
  RoomPage,
  RoomsView,
  HomeAssistantSyncPage,
  SettingsPage,
};

export type ComponentKey = keyof typeof componentMap;

export default componentMap;
