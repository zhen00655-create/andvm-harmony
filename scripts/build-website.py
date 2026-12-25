#!/usr/bin/env python3
"""Render the bilingual GitHub Pages site using the Python standard library."""
import argparse
import json
from html import escape
from pathlib import Path
import shutil
from string import Template
import sys

SOURCE = Path(__file__).resolve().parents[1] / 'website'
sys.dont_write_bytecode = True
sys.path.insert(0, str(SOURCE))
from content import FEATURES, ROADMAP, CHANGES

BASE = 'https://harmosail.garychang.cn/'
REPO = 'https://github.com/GaryChangCN/HarmoSail'
SOURCE_BRANCH = REPO + '/blob/main/'
UPSTREAM = 'https://github.com/imxieyi/Kernarium'
APPGALLERY = 'https://appgallery.huawei.com/app/detail?id=cn.garychang.harmonsail'
BRAND = 'HarmoSail / 鸿舟'
PAGES = {'index': ('Overview', '概览'), 'features': ('Features', '功能'),
         'roadmap': ('Roadmap', '路线图'), 'changelog': ('Changelog', '更新记录'),
         'privacy': ('Privacy', '隐私政策')}
DESCRIPTIONS = {
    'index': ('Debian 13, multiple terminals and an on-demand GPU desktop on HarmonyOS, inspired by Kernarium and using parts of its implementation.', '受 Kernarium 启发并使用其部分实现，在鸿蒙上使用 Debian 13、多会话终端和按需启动的 GPU 桌面。'),
    'features': ('Features in the current development build; phone captures from Pura X Max.', '当前开发版功能与 Pura X Max 真机画面。'),
    'roadmap': ('Planned improvements to performance, window management and compatibility.', '性能、窗口管理与兼容性的后续改进方向。'),
    'changelog': ('Selected milestones from the public source history.', '功能更新、体验改进与问题修复。'),
    'privacy': ('鸿舟 privacy policy, permissions and contact information (Chinese).', '鸿舟隐私政策、权限用途和联系方式。'),
}
COMMAND = 'git clone \\\n  https://github.com/GaryChangCN/HarmoSail.git\ncd HarmoSail'


def link(url, label, style=''):
    return f'<a class="{style}" href="{escape(url, quote=True)}">{escape(label)}</a>'


class Page:
    def __init__(self, name, zh):
        self.name = name
        self.zh = zh
        self.prefix = '../' if zh else ''
        self.file = name + '.html'

    def t(self, en, zh):
        return zh if self.zh else en

    def art(self, shot, framed):
        labels = {
            'pura-inner-desktop': ('Floating Linux Files window on the unfolded Pura X Max', 'Pura X Max 内屏上的 Linux 浮动文件窗口'),
            'pura-cover-desktop': ('Linux wallpaper, shortcuts and taskbar on the Pura X Max cover display', 'Pura X Max 外屏的 Linux 壁纸、快捷方式和任务栏'),
            'pura-cover-terminal': ('Debian terminal showing ARM64, Node.js and npm versions', 'Debian 终端显示 ARM64、Node.js 和 npm 版本'),
            'pura-cover-sessions': ('Two independent terminals in the session switcher', '会话面板中显示两个独立终端'),
            'pura-cover-appearance': ('Dark mode and four accent palettes in Appearance settings', '外观设置中的深色模式和四种配色'),
        }
        alt = self.t(*labels[shot])
        src = self.prefix + 'assets/' + shot + ('-phone.png' if framed else '.jpg')
        return f'<img src="{src}" alt="{alt}" decoding="async">'

    def home(self):
        t = self.t
        build = SOURCE_BRANCH + 'docs/build.md'
        first = link(APPGALLERY, t('Get it on AppGallery ↗', '华为应用市场下载 ↗'), 'button')
        second = link('#build', t('Build from source', '从源码构建'), 'button secondary')
        hero = f'''<section class="hero"><div class="wrap hero-grid"><div>
<h1>{t("Debian Linux", "Debian Linux")}<br><em>{t("on HarmonyOS.", "在鸿蒙上运行")}</em></h1>
<p class="desc">{t("A terminal when you need to work. A GPU desktop when you need windows. One Debian system, with your files and processes shared across both.", "打开终端开始工作，需要窗口时再启动 GPU 桌面。文件、进程和网络，都在同一套 Debian 中。")}</p>
<div class="actions">{first}{second}</div>
<p class="store-note">{t('Listed as 鸿舟 on Huawei AppGallery.', '应用市场内名称为「鸿舟」。')} {link('changelog.html', t('What’s new in 0.1.1 →', '查看 0.1.1 更新 →'))}</p>
<p class="credit">{t("Inspired by imxieyi’s", "受")} {link(UPSTREAM, "Kernarium")} {t("and using parts of its implementation.", "（作者 imxieyi）启发，并使用其部分实现。")}</p></div>
<div class="devices"><div class="rear">{self.art("pura-inner-desktop",True)}</div><div class="front">{self.art("pura-cover-desktop",True)}</div></div></div></section>'''
        cards = ''.join(f'<article class="card"><h3>{t(en,zh)}</h3><p>{t(a,b)}</p></article>' for en,zh,a,b in FEATURES[:3])
        summary = f'''<section class="wrap section"><h2>{t("Inside HarmoSail", "鸿舟的功能")}</h2><div class="cards">{cards}</div>{link("features.html",t("Explore every feature →","查看全部功能 →"),"detail-link")}</section>'''
        shots = []
        for name, title, desc in [
            ('pura-inner-desktop', t('Inner screen · Linux windows','内屏 · Linux 窗口'),
             t('The GPU-rendered desktop and its independent Files window run inside Debian. Move, resize or maximize the window.', 'GPU 桌面和独立文件窗口运行在 Debian 内，可移动、调整大小与最大化。')),
            ('pura-cover-terminal', t('Cover screen · Terminal','外屏 · 终端'),
             t('System-installed Node.js and npm, ANSI colors and a compact keyboard shortcut row.', '系统预装 Node.js 和 npm，保留 ANSI 颜色与紧凑的快捷键。')),
            ('pura-cover-sessions', t('Independent terminals','独立终端会话'),
             t('Switch, create, rename or close a shell from a full-width bottom sheet.', '从底部全宽面板切换、新建、重命名或关闭 shell。')),
            ('pura-cover-appearance', t('Make it yours','选择你的外观'),
             t('System, light or dark appearance, with four accent palettes under App Settings.', '在「App 设置」中选择跟随系统、浅色、深色模式与四种配色。'))]:
            shots.append(f'<figure><a href="{self.prefix}assets/{name}.jpg">{self.art(name,True)}</a><figcaption><strong>{title}</strong>{desc}</figcaption></figure>')
        gallery = f'''<section class="wrap section"><h2>{t("On the Pura X Max", "Pura X Max 真机画面")}</h2><p class="intro">{t("Application views captured on Pura X Max. Select an image for a closer look.", "画面来自 Pura X Max 上的应用。点击图片可查看大图。")}</p><div class="gallery">{"".join(shots)}</div></section>'''
        instructions = t("Build the full unsigned HAP from main on GitHub Actions with phone_hap enabled, then sign locally for your device.", "从 main 分支在 GitHub Actions 开启 phone_hap 构建完整未签名 HAP，再在本机为自己的设备签名。")
        architecture = f'''<section class="wrap section"><h2>{t("How it runs", "运行原理")}</h2><p class="intro">{t("The ARM64 User-Mode Linux kernel runs natively in the HarmonyOS process. Debian applications use the complete Kernarium ARM64 engine and software MMU. The development app has no mixed-backend fallback and does not enable AOT. Weston and the Linux desktop render through EGL/OpenGL ES and Virgl; ArkUI presents the result and handles input. Arbitrary Linux programs do not run at native speed.", "ARM64 User-Mode Linux 内核在鸿蒙进程中原生执行。Debian 应用使用完整 Kernarium ARM64 执行器和软件 MMU。开发版没有混合后端回退，不启用 AOT。Weston 和 Linux 桌面通过 EGL/OpenGL ES、Virgl 绘制，ArkUI 负责显示与输入。不能把它理解为任意 Linux 程序都能原生速度运行。")}</p><div class="actions">{link(SOURCE_BRANCH+"docs/architecture.md",t("Architecture ↗","架构说明 ↗"),"detail-link")}{link(SOURCE_BRANCH+"AGENTS.md",t("Contributor and agent guide ↗","开发者与 AI 协作指南 ↗"),"detail-link")}</div></section>'''
        return hero + summary + gallery + architecture + f'''<section id="build" class="wrap section build"><div><h2>{t("Build from source", "从源码构建")}</h2><p class="intro">{instructions}</p><div class="actions">{link(build,t("Full build guide ↗","完整版构建指南 ↗"),"button")}{link(SOURCE_BRANCH+"docs/third-party.md",t("Distribution notes","再分发说明"),"detail-link")}</div></div>
<div class="command"><div class="command-top"><strong>{t("Get the source", "获取源码")}</strong><button hidden data-copy data-success="{t("Copied.","已复制。")}" data-fallback="{t("Commands selected. Copy manually.","已选中命令，请手动复制。")}">{t("Copy","复制")}</button></div><pre><code>{COMMAND}</code></pre><small role="status"></small></div></section>'''

    def details(self):
        t = self.t
        if self.name == 'privacy':
            policy = json.loads((SOURCE.parent/'entry/src/main/resources/rawfile/privacy-policy.json').read_text())
            content = ''.join('<section><h2>' + escape(section['title']) + '</h2>' +
                ''.join('<p>' + escape(paragraph) + '</p>' for paragraph in section['body'].split('\n\n')) +
                '</section>' for section in policy['sections'])
            return ('<article class="wrap detail privacy-policy" lang="zh-CN"><h1>' + escape(policy['title']) +
                '</h1><p>更新／生效日期：' + escape(policy['version']) + '</p><p>开发者：' +
                escape(policy['operator']) + '</p><p>隐私联系邮箱：' +
                link('mailto:' + policy['contact'], policy['contact']) + '</p>' + content + '</article>')
        if self.name == 'changelog':
            rows = [(date + ' · ' + t(en,zh), t(a,b), link(REPO+'/commit/'+sha,sha+' ↗') if sha else link(SOURCE_BRANCH+'CHANGELOG.md', t('Changelog','更新记录'))) for date,en,zh,a,b,sha in CHANGES]
            source = link(REPO+'/commits/main/',t('Full commit history ↗','完整提交历史 ↗'),'detail-link')
        else:
            data = FEATURES if self.name == 'features' else ROADMAP
            rows = [(t(en,zh),t(a,b),'') for en,zh,a,b in data]
            source = link(SOURCE_BRANCH+'docs/mobile-desktop.md',t('Desktop and browser guide ↗','桌面与浏览器使用指南 ↗'),'detail-link')
        content = ''.join(f'<article class="row"><h3>{heading}</h3><div><p>{body}</p>{detail}</div></article>' for heading,body,detail in rows)
        return f'<div class="wrap detail"><h1>{t(*PAGES[self.name])}</h1><p class="intro">{t(*DESCRIPTIONS[self.name])}</p><div class="rows">{content}</div>{source}</div>'

    def render(self, layout):
        t = self.t
        nav = []
        for name, labels in PAGES.items():
            active = ' aria-current="page"' if self.name == name else ''
            nav.append(f'<a href="{name}.html"{active}>{t(*labels)}</a>')
        path = '' if self.name == 'index' else self.file
        return layout.substitute(language=t('en','zh-CN'),title=(t('Debian Linux on HarmonyOS','在鸿蒙上运行 Debian Linux') if self.name=='index' else t(*PAGES[self.name]))+' · '+BRAND,
            brand=BRAND,appgallery=APPGALLERY,download=t('AppGallery ↗','应用市场下载 ↗'),
            description=t(*DESCRIPTIONS[self.name]),base=BASE,canonical=BASE+t('','zh/')+path,
            en_url=BASE+path,zh_url=BASE+'zh/'+path,prefix=self.prefix,repo=REPO,source=SOURCE_BRANCH,upstream=UPSTREAM,
            skip=t('Skip to content','跳至正文'),navigation=t('Project navigation','项目导航'),nav=''.join(nav),
            alternate=t('zh/','../')+self.file,otherlang=t('zh-CN','en'),switch=t('中文','EN'),
            main=self.home() if self.name=='index' else self.details(),notices=t('Third-party notices','第三方声明'),issues=t('Issues','反馈'),privacy=t('Privacy','隐私政策'))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path, help='new or empty output directory')
    out = parser.parse_args().output
    out.mkdir(exist_ok=True, parents=True)
    if any(out.iterdir()):
        parser.error('output directory must be empty')
    for file in ('styles.css','app.js'):
        shutil.copyfile(SOURCE/file, out/file)
    shutil.copytree(SOURCE/'assets', out/'assets')
    layout = Template((SOURCE/'layout.html').read_text())
    urls = []
    for zh in (False, True):
        dst = out/'zh' if zh else out
        dst.mkdir(exist_ok=True)
        for name in PAGES:
            page = Page(name, zh)
            (dst/page.file).write_text(page.render(layout))
            urls.append(BASE+('zh/' if zh else '')+('' if name=='index' else page.file))
    (out/'sitemap.xml').write_text('<?xml version="1.0" encoding="UTF-8"?>\n<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">' + ''.join(f'<url><loc>{url}</loc></url>' for url in urls) + '</urlset>\n')


if __name__ == '__main__':
    main()
