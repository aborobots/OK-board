#pragma once
/* Separate atlas/text for this page; existing menu and subtitle fonts stay intact. */
static const char *const wb_agent_titles[3][6]={
    {"OFFLINE","WAITING","READY","WORKING","REVIEW","DONE"},
    {"未连接","等待同步","就绪","正在工作","等待确认","已完成"},
    {"未連線","等待同步","就緒","正在工作","等待確認","已完成"}
};
static const char *const wb_agent_buttons[3][3]={
    {"DELETE","HOLD TO TALK","CONFIRM"},
    {"删除","按住说话","确认"},
    {"刪除","按住說話","確認"}
};
static const char *const wb_agent_recording[3]={"LISTENING","正在录音","正在錄音"};
