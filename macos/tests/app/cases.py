"""真实应用测试的用例。编号与 docs/release-testing.md 一致，由 scripts/test-apps.py 执行。

keys 的写法见 app_test_driver.mm；<wait> 表示停一下，等候选出来。
expect 是上屏后的完整文字，或 re.compile(...)（整串匹配）。
core=True 的用例在每个应用里都跑，其余只在第一个应用里跑（--full 时全部应用都跑）。
"""
import re
from collections import namedtuple

Case = namedtuple('Case', 'id title keys expect config core skip')
CASES = []

HAN = '[\u4e00-\u9fff]'


def add(id, title, keys, expect, config=None, core=False, skip=()):
    CASES.append(Case(id, title, keys, expect, config or {}, core, tuple(skip)))


def han(pattern):
    return re.compile(pattern.replace('H', HAN))


QUANPIN = {}
SHUANGPIN = {'input.schema': 'shuangpin'}
JAPANESE = {'input.mode': 'japanese'}
TERMINALS = ('kitty', 'ghostty', 'terminal')

# ---- 全拼
add('QP-01', '词组，空格上屏', 'nihao<wait><space>', '你好', core=True)
add('QP-02', '整句', 'jintiantianqizhenhao<wait><space>', '今天天气真好', core=True)
add('QP-03', '回车上屏原始字母', 'nihao<wait><enter>', 'nihao', core=True)
add('QP-04', 'Esc 取消，不留字', 'nihao<wait><esc>', '', core=True, skip=TERMINALS)
add('QP-05', '数字选第二个候选', 'shi<wait>2', han('H'), core=True)
add('QP-06', '退格后继续输入', 'nihaoo<wait><backspace><wait><space>', '你好', core=True)
add('QP-07', '隔音符', "xi'an<wait><space>", '西安')
add('QP-08', '简拼', 'zhly<wait><space>', han('致力于|张靓颖'))
add('QP-09', '减号等号翻页后选词', 'shi<wait>=<wait>-<wait>=<wait>1', han('H'))
add('QP-10', '方向键移动高亮', 'shi<wait><down><wait><space>', han('H'))
add('QP-11', '分段选词造词', 'nihaozhongguo<wait><space><wait>', '你好中国')
add('QP-12', '长词前缀补全', 'zhonghuarenmin<wait>2', '中华人民共和国')
add('QP-13', '大写开头原样输入', 'NiDa<wait><space>', 'NiDa')
add('QP-14', '连续快速输入', 'nihao<space>zhongguo<space>nihao<space>', '你好中国你好', core=True)
add('QP-15', '纠错：相邻字母颠倒', 'sahng<wait><space>', '上', {'quanpin.autocorrect_transposition': True})
add('QP-16', '模糊音 z/zh', 'zongwen<wait><space>', '中文',
    {'input.fuzzy_pinyin': True, 'input.fuzzy_seeded': True, 'input.fuzzy_z_zh': True})
add('QP-17', '以词定字：首字', 'zhongguo<wait>[', '中')
add('QP-18', '以词定字：末字', 'zhongguo<wait>]', '国')

# ---- 双拼：九个方案各打「你好」和「星期」，后者区分 ing 的键位
for number, (schema, name, hello, week) in enumerate((
        ('xiaohe', '小鹤', 'nihc', 'xkqi'), ('ziranma', '自然码', 'nihk', 'xyqi'),
        ('shoudao', '首道', 'nihd', 'xgqi'), ('microsoft', '微软', 'nihk', 'x;qi'),
        ('sogou', '搜狗', 'nihk', 'x;qi'), ('ziguang', '紫光', 'nihq', 'x;qi'),
        ('zhinengabc', '智能ABC', 'nihk', 'xyqi'), ('guobiao', '国标', 'nihc', 'xjqi'),
        ('pinyinjiajia', '拼音加加', 'nihd', 'xqqi')), 1):
    add(f'SP-{number:02}', name, f'{hello}<wait><space>{week}<wait><space>', han('你好(星期|兴起)'),  # 两个词同音，先后取决于词频
        {**SHUANGPIN, 'input.shuangpin_schema': schema}, core=schema == 'xiaohe')
add('SP-10', 'Shift+回车上屏全拼', 'nihc<wait><shift+enter>', 'nihao', SHUANGPIN)
add('SP-11', '超级简拼 J 模式', 'Jnu<wait><space>', han('你说|您是|你是'), SHUANGPIN)

# ---- 五笔
WUBI = {'input.schema': 'wubi'}
add('WB-01', '86：词组', 'khlg<wait><space>', '中国', {**WUBI, 'input.wubi_schema': 'wubi86'}, core=True)
add('WB-02', '86：四码唯一自动上屏', 'jegd', '明天', {**WUBI, 'input.wubi_schema': 'wubi86'})
add('WB-03', '86：第五码顶字上屏', 'wqvbkhlg<wait><space>', '你好中国', {**WUBI, 'input.wubi_schema': 'wubi86'})
add('WB-04', '98：单字', 'kg<wait><space>', '号', {**WUBI, 'input.wubi_schema': 'wubi98'})
add('WB-05', '新世纪：单字', 'ent<wait><space>', '力', {**WUBI, 'input.wubi_schema': 'wubixsj'})
add('WB-06', 'z 键通配', 'zhlg<wait><space>', han('H+'),
    {**WUBI, 'input.wubi_schema': 'wubi86', 'input.wubi_z_mode': 'wildcard'})
add('WB-07', '五笔拼音混输', 'nihao<wait><space>', '你好',
    {**WUBI, 'input.wubi_schema': 'wubi86', 'input.wubi_mixed_pinyin': True})

# ---- 注音、日语
add('ZY-01', '注音大千键位', 'su3cl3<wait><enter>', '你好', {'input.schema': 'zhuyin'})
add('JP-01', '罗马字转汉字', 'nihongo<wait><space>', '日本語', JAPANESE, core=True)
add('JP-02', '回车上屏假名', 'sakura<wait><enter>', 'さくら', JAPANESE)
add('JP-03', 'F7 转片假名', 'sakura<wait><f7>', 'サクラ', JAPANESE)
add('JP-04', '日语标点', ',.', '、。', JAPANESE)
add('JP-05', 'JIS 假名直输', 'aq<wait><enter>', 'ちた', {**JAPANESE, 'input.japanese_schema': 'jis_kana'})
add('JP-06', '中文下 R 临时日语，之后回到中文', 'Rnihongo<wait><space><wait>nihao<wait><space>', '日本語你好')

# ---- 辅助码
add('HC-01', '全拼双码（自然码）', 'niRE<wait><space>', '你', {'helpcode.quanpin_helpcode': True})
add('HC-02', '翻页触发辅助码', 'ni<wait>=<wait>re<wait><space>', '你',
    {'helpcode.quanpin_helpcode': True, 'helpcode.paging_helpcode_minus_equal': True})
HELP_SP = {**SHUANGPIN, 'helpcode.shuangpin_helpcode': True}
add('HC-03', '双拼末尾直接辅助码（蓝天）', 'nirX<wait><space>', '你', HELP_SP)
add('HC-04', '双拼分号引导辅助码', 'ni;rx<wait><space>', '你', {**HELP_SP, 'helpcode.shuangpin_helpcode_direct': False})
add('HC-05', '双拼句中辅助码', 'ni`rhc<wait><space>', '你好',
    {**HELP_SP, 'helpcode.shuangpin_helpcode_direct': False, 'helpcode.shuangpin_mid_sentence_helpcode': True})
add('HC-06', '双拼直接辅助码（万象式）', 'nirx/hc<wait><space>', '你好',
    {**HELP_SP, 'helpcode.shuangpin_direct_helpcode': True})

# ---- 中英文与英文候选
add('EN-01', 'Shift 切英文再切回', '<shift><wait>abc<shift><wait>nihao<wait><space>', 'abc你好', core=True)
add('EN-02', '输入中按 Shift，字母上屏并切英文', 'ni<wait><shift><wait>hao<shift>', 'nihao', core=True)
add('EN-03', '英文候选模式，选词补空格', '<ctrl+shift+e><wait>hello<wait><space><ctrl+shift+e>', 'hello ', core=True,
    skip=('kitty', 'ghostty'))
add('EN-04', '英文候选跟随大小写', '<ctrl+shift+e><wait>Hello<wait><space><ctrl+shift+e>', 'Hello ')
add('EN-05', '中英文间自动加空格', 'nihao<wait><space><shift>abc<shift><wait>zhongguo<wait><space>', '你好abc 中国',
    {'input.chinese_ascii_spacing': True}, skip=TERMINALS)
add('EN-06', 'Y 临时英文，之后回到中文', 'Yhello<wait><space><wait>nihao<wait><space>', re.compile('hello ?你好'))

# ---- 标点与全半角
add('PU-01', '中文标点', ',.?!:', '，。？！：', core=True)
add('PU-02', '顿号、省略号、破折号', '\\^_', '、……——', core=True)
OTHERS = ('chrome', 'edge', 'firefox', 'vscode', *TERMINALS)
add('PU-03', '成对标点补全，光标在中间', '(nihao<wait><space>', '（你好）', skip=OTHERS)
add('PU-10', '成对标点嵌套，右括号跳过已补的一半', '(<lt>nihao<wait><space><gt>)<wait>zhongguo<wait><space>', '（《你好》）中国', skip=OTHERS)
add('PU-11', '左括号后打字，不会落到括号外', '(nihao<wait><space>', re.compile('（你好）?'), core=True)
add('PU-18', '左右引号', '"nihao<wait><space>"', '“你好”', core=True)
add('PU-04', '标点顶首选上屏', 'nihao<wait>!', '你好！', core=True)  # 逗号句号在有候选时默认翻页
add('PU-05', 'Ctrl+. 切英文标点再切回', '<ctrl+.><wait>,<ctrl+.><wait>,', ',，')
add('PU-06', 'Ctrl+Shift+空格切全角再切回', '<ctrl+shift+space><wait>1<ctrl+shift+space><wait>1', '１1')
SMART = {'input.smart_punctuation': True}
add('PU-07', '智能标点：标点后按空格转英文', 'nihao<wait><space>,<wait><space>', '你好,',
    {**SMART, 'input.smart_punctuation_space_convert': True}, core=True)
add('PU-08', '智能标点：数字后直出', '3.14', '3.14', {**SMART, 'input.smart_punctuation_direct_digit': True})
add('PU-09', '标点锁定为英文', 'nihao<wait><space>,', '你好,', {'input.punctuation_lock': 'english'})

# ---- 候选
add('CD-01', '分号、单引号选二三候选', 'shi<wait>;', han('H'), {'input.second_third_semicolon_quote': True})
add('CD-02', '左 Shift 选第二候选，不切英文', 'shi<wait><shift><wait>nihao<wait><space>', han('H你好'),
    {'input.second_third_shift': True})
add('CD-03', '繁体输出', 'zhongguo<wait><space>', '中國', {'input.character_set': 'traditional'})
add('CD-04', 'Ctrl+Shift+F 切繁体再切回', '<ctrl+shift+f><wait>zhongguo<wait><space><ctrl+shift+f><wait>zhongguo<wait><space>',
    '中國中国')
add('CD-05', '调频：选过的候选下次排第一', 'shi<wait>3<wait>shi<wait><space>', re.compile(f'({HAN})\\1'),
    {'frequency_adjustment.mode': 'pin'})
add('CD-06', '竖排候选窗选词', 'nihao<wait><space>', '你好', {'appearance.candidate_window_layout': 'vertical'})

# ---- 快捷模式
add('QM-01', 'T 日期', 'Trq<wait><space>', re.compile(r'\d{4}\D\d{1,2}\D\d{1,2}\D?'))
add('QM-02', 'T 指定日期', 'T20241225<wait><space>', re.compile(r'2024\D12\D25\D?'))
add('QM-03', 'U 部件拆字', 'Uririri<wait><space>', '晶')
add('QM-04', 'V 算式', 'V1+2*3<wait><enter>', '7')
add('QM-05', 'V 数字转中文', 'V123<wait>b', '一百二十三')
add('QM-06', 'S 符号', 'Salpha<wait><space>', 'α')
add('QM-07', 'E 表情', 'Exiaolian<wait><space>', '😀', {'utility.emoji_mode': True})
add('QM-08', 'M 颜文字', 'Mkiss<wait><space>', re.compile('.{3,}'), {'utility.kaomoji_mode': True})
add('QM-09', '日期混入候选', 'rq<wait>2', re.compile(r'\d{4}\D\d{1,2}\D\d{1,2}\D?'))
add('PU-19', '连续快打 Shift 符号，不误切中英文', '?!?!?!?!', '？！？！？！？！', core=True)

# Ghostty 把输入法吃掉、但没有立刻产生文字的键再发给终端一次，也不给输入法读文档（见 docs/release-testing.md）。
GHOSTTY_LIMITS = {'JP-04', 'JP-05', 'EN-04', 'PU-05', 'PU-06', 'PU-07', 'CD-04'}
CASES[:] = [c._replace(skip=c.skip + ('ghostty',)) if c.id in GHOSTTY_LIMITS else c for c in CASES]
