#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
enum {WB_SFX_NONE,WB_SFX_SELECT,WB_SFX_START,WB_SFX_SCORE,WB_SFX_HIT,WB_SFX_END,
      WB_SFX_IDLE,WB_SFX_RUN,WB_SFX_ASK,WB_SFX_DONE,WB_SFX_OFFLINE,WB_SFX_SPLASH};
typedef struct {int context,agent,phase,selected,score,lives;unsigned repeats;uint32_t next;} wb_sfx_policy_t;
/* Context 0=other, 1=Agent, 2=games. Updates only on actual changes, never each repaint. */
static inline unsigned wb_sfx_observe(wb_sfx_policy_t *p,int context,int agent,int phase,int selected,int score,int lives,uint32_t now){
    unsigned result=0;
    if(context!=1)p->repeats=0;
    if(context==1){
        if(p->context!=1||p->agent!=agent){
            p->repeats=0;
            if(agent==1)result=WB_SFX_IDLE;
            if(agent==2)result=WB_SFX_RUN;
            if(agent==3)result=WB_SFX_ASK;
            if(agent==4){result=WB_SFX_DONE;p->repeats=2;p->next=now+1600;}
            if(agent<=0&&p->context==1&&p->agent>0)result=WB_SFX_OFFLINE;
        }else if(agent==4&&p->repeats&&(int32_t)(now-p->next)>=0){result=WB_SFX_DONE;p->repeats--;p->next=now+1600;}
    }else if(context==2){
        if(p->context!=2)result=WB_SFX_SELECT;
        else if(phase!=p->phase){
            if(phase==1)result=WB_SFX_SELECT; /* ready */
            if(phase==3)result=WB_SFX_START;  /* playing */
            if(phase==4||phase==5)result=WB_SFX_END;
        }else if(phase==3){
            if(lives<p->lives)result=WB_SFX_HIT;
            else if(score>p->score&&(selected!=2||score/50>p->score/50))result=WB_SFX_SCORE;
        }else if(selected!=p->selected)result=WB_SFX_SELECT;
    }
    p->context=context;p->agent=agent;p->phase=phase;p->selected=selected;p->score=score;p->lives=lives;return result;
}
typedef struct {unsigned effect,at,phase,rng;int filtered;} wb_sfx_voice_t;
static inline bool wb_sfx_can_play(bool enabled,bool recording,bool microphone,bool ready,bool speaker,uint32_t seen,uint32_t now){return enabled&&!recording&&!microphone&&ready&&speaker&&now-seen<500;}
static inline bool wb_sfx_event_ready(bool enabled,bool recording,bool microphone,bool ready,bool speaker,uint32_t seen,uint32_t now){return wb_sfx_can_play(enabled,recording,microphone,ready,speaker,seen,now)||!enabled||recording||!ready||!speaker||now-seen>=500;}
static inline void wb_sfx_start(wb_sfx_voice_t *v,unsigned effect){v->effect=effect;v->at=v->phase=0;v->filtered=0;}
static inline unsigned wb_sfx_length(unsigned effect){
    static const unsigned ms[]={0,70,260,130,150,420,120,220,360,540,260,320};
    return effect<sizeof(ms)/sizeof(ms[0])?ms[effect]*24:0;
}
static inline int wb_sfx_sine(unsigned phase){
    static const int16_t quarter[]={0,1608,3212,4808,6393,7962,9512,11039,12539,14010,15446,16846,18204,19519,20787,22005,23170,24279,25329,26319,27245,28105,28898,29621,30273,30852,31356,31785,32137,32412,32609,32728,32767};
    unsigned quadrant=(phase>>14)&3,at=phase&16383;
    if(quadrant&1)at=16384-at;
    unsigned index=at>>9,fraction=at&511;
    int value=quarter[index];
    if(index<32)value+=(quarter[index+1]-value)*(int)fraction/512;
    return quadrant>=2?-value:value;
}
/* Integer-only, bounded quiet PCM; no oscillator pins, heap, files, queue or extra task. */
static inline bool wb_sfx_render(wb_sfx_voice_t *v,int16_t *out,size_t count,bool sand,uint32_t now){
    bool audible=false;unsigned length=wb_sfx_length(v->effect);
    for(size_t i=0;i<count;i++){
        int sample=0;
        if(v->at<length){
            unsigned ms=v->at/24,hz=640;
            switch(v->effect){
            case WB_SFX_SELECT:hz=900;break;
            case WB_SFX_START:hz=ms<130?523:784;break;
            case WB_SFX_SCORE:hz=ms<65?988:1318;break;
            case WB_SFX_HIT:hz=320-ms;break;
            case WB_SFX_END:hz=ms<140?622:ms<280?494:330;break;
            case WB_SFX_IDLE:hz=440;break;
            case WB_SFX_RUN:hz=ms<110?392:587;break;
            case WB_SFX_ASK:hz=ms<180?784:1046;break;
            case WB_SFX_DONE:hz=ms<180?659:ms<360?831:988;break;
            case WB_SFX_OFFLINE:hz=ms<130?440:294;break;
            case WB_SFX_SPLASH:{
                unsigned age=v->at<3360?v->at:v->at-3360;
                hz=v->at<3360?1800-age*1100/3360:1250-age*650/4320;
                break;
            }
            default:break;
            }
            v->phase+=(hz*65536u)/24000u;unsigned phase=v->phase&65535;
            int triangle=phase<32768?(int)phase*2-32768:98304-(int)phase*2;
            int envelope=480;if(v->at<480)envelope=(int)v->at;
            if(length-v->at<480)envelope=(int)(length-v->at);
            /* Fade each note boundary as well as the complete sound. */
            unsigned note=v->effect==WB_SFX_DONE?4320:v->effect==WB_SFX_ASK?4320:0;
            if(note){unsigned pos=v->at%note;if(pos<240&&envelope>(int)pos*2)envelope=(int)pos*2;if(note-pos<240&&envelope>(int)(note-pos)*2)envelope=(int)(note-pos)*2;}
            sample=triangle*envelope/480/8;
            if(v->effect==WB_SFX_SPLASH){
                /* Two clean droplets, no noise bed or triangle harmonics.
                 * 3ms attack + squared decay gives a soft onset and clear ring. */
                bool first=v->at<3360;
                unsigned age=first?v->at:v->at-3360,span=first?2640:4080;
                sample=0;
                if(age<span){
                    int decay=(int)(span-age)*256/(int)span;
                    int gain=(first?3800:2900)*decay/256*decay/256;
                    if(age<72)gain= gain*(int)age/72;
                    sample=wb_sfx_sine(v->phase)*gain/32768;
                }
            }
            v->at++;audible=true;
        }else if(sand){
            /* Match the RGB hourglass: 3.4s pour, pause, flip, 4.4s total. */
            unsigned phase=(now+(unsigned)(i/24))%4400;
            if(phase<3400){
                v->rng=v->rng*1664525u+1013904223u;int grain=(int)((v->rng>>16)&2047)-1024;
                int envelope=80;if(phase<80)envelope=(int)phase;if(3400-phase<80)envelope=(int)(3400-phase);
                unsigned grain_phase=v->at++%480;int texture=32+(int)(grain_phase<240?grain_phase:480-grain_phase)*32/240;
                sample=grain*envelope/80*texture/64/3;audible=true;
            }
        }
        v->filtered+=(sample-v->filtered)/3;out[i]=(int16_t)v->filtered;
    }
    return audible;
}
void wb_audio_sfx(unsigned effect,bool enabled,bool sand,uint32_t now);
