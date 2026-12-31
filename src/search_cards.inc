// Layout only the current batch. All ranges refer to the original string,
// including when normalization expands a ligature or skips word spaces.
static std::vector<TextSpan> result_lines(HDC dc,const std::wstring &s,int a,int end,int width,const std::vector<TextSpan> &marks) {
    std::vector<TextSpan> lines;
    while (a<end) {
        if (s[a]==L'\n' || s[a]==L' ') { ++a; continue; }
        SIZE size{}; int fit=0;
        int count=std::min(512,end-a);
        GetTextExtentExPointW(dc,s.data()+a,count,width,&fit,nullptr,&size);
        int b=a+std::max(1,fit);
        int hard=a;
        while (hard<b && s[hard]!=L'\n') ++hard;
        if (hard<b) b=hard;
        if (b<end && IS_LOW_SURROGATE(s[b])) b+=(b==a+1?1:-1);
        if (b<end && b>a+1) {
            auto word=[](wchar_t c){return c<128 && iswalnum(c);};
            if (word(s[b-1]) && word(s[b])) {
                int j=b;
                while (j>a && word(s[j-1])) --j;
                if (j>a) b=j;
            }
            if (wcschr(L"。，！？、：；）】》”’.,!?",s[b]) && b>a+1) {
                while (b>a+2 && wcschr(L"）】》”’)]",s[b-1])) --b;
                --b;
                if (IS_LOW_SURROGATE(s[b])) --b;
            }
            while (b>a+1 && wcschr(L"（【《“‘",s[b-1])) --b;
        }
        // Keep short highlighted words together, unless a word fills
        // the entire line. The next iteration must always make progress.
        auto next=std::lower_bound(marks.begin(),marks.end(),b,[](auto span,int pos){return span.second<=pos;});
        if (next!=marks.end() && next->first>a && next->first<b && next->second-next->first<=12)
            b=next->first;
        if (b<=a) b=a+(IS_HIGH_SURROGATE(s[a])?2:1);
        lines.emplace_back(a,b); a=b;
    }
    return lines;
}

// A structural newline in the search index can be a table-cell boundary.
// Use the next short cell only in a run of short, unpunctuated lines.
// This is display context, never an additional match or a jump target.
static bool compact_cells(const std::wstring &s,int a,int b,int minimum) {
    int n=0,len=0;
    for (int i=a;i<b;++i) {
        if (s[i]==L'\n') {
            if (!len) return false;
            ++n; len=0;
        } else if (++len>32 || wcschr(L"。！？!?；：.．",s[i])) return false;
    }
    return n+(len>0)>=minimum;
}
static int next_cell(const PageMatches &p,int k) {
    auto &r=p.sentences[k];
    auto &s=p.text;
    if (r.end-r.begin>16 || (r.begin && s[r.begin-1]!=L'\n')) return r.end;
    int n=(int)s.size(), a=r.end;
    while (a<n && s[a]==L' ') ++a;
    if (a>=n || s[a]!=L'\n') return r.end;
    int b=a+1;
    while (b<n && b-a<=32 && s[b]!=L'\n') ++b;
    if (b==a+1 || b-a>33 || (k+1<(int)p.sentences.size() && p.sentences[k+1].begin<b)) return r.end;
    int start=r.begin, finish=b;
    for (int i=0;i<2 && start>0;++i) {
        int j=start-1;
        while (j>0 && s[j-1]!=L'\n' && start-j<=33) --j;
        if (start-j>33 || !compact_cells(s,j,start,1)) break;
        start=j;
    }
    if (finish<n) {
        int j=finish+1;
        while (j<n && s[j]!=L'\n' && j-finish<=32) ++j;
        if (j-finish<=33 && compact_cells(s,finish+1,j,1)) finish=j;
    }
    return compact_cells(s,start,finish,4)?b:r.end;
}

// Work exclusively in source offsets. Structural cues affect presentation,
// never the predicate for "same sentence" or the PDF highlight coordinates.
namespace passage {
using View=std::wstring_view;
static bool blank(wchar_t c) { return c==L' ' || c==L'\t' || c==L'　' || c==0xa0 || c==L'\r'; }
static View trim(View t) {
    while (!t.empty() && blank(t.front())) t.remove_prefix(1);
    while (!t.empty() && blank(t.back())) t.remove_suffix(1);
    return t;
}
static bool digit(wchar_t c) { return (c>=L'0' && c<=L'9') || (c>=L'０' && c<=L'９'); }
static bool numeral(wchar_t c) { return digit(c) || wcschr(L"零〇一二三四五六七八九十百千万两壹贰叁肆伍陆柒捌玖拾",c); }
static int major(View t) {
    if (t.size()<2) return 0;
    if (t[0]==L'第') {
        size_t i=1;
        while (i<t.size() && i<14 && (numeral(t[i]) || blank(t[i]))) ++i;
        if (i>1 && i<t.size() && wcschr(L"章节篇部卷讲单课",t[i])) {
            if (t[i]==L'单' && t.substr(i,2)!=L"单元") return 0;
            return (int)i+((t.substr(i,2)==L"单元" || t.substr(i,2)==L"部分")?2:1);
        }
    }
    if (t.front()<128) {
        auto low=lower_wide(std::wstring(t.substr(0,32)));
        for (View word:{L"chapter ",L"section ",L"part ",L"unit ",L"appendix "}) {
            if (!low.starts_with(word)) continue;
            size_t j=word.size();
            while (j<low.size() && (digit(low[j]) || wcschr(L"ivxlcdm",low[j]))) ++j;
            if (j>word.size() && (j==low.size() || !iswalpha(low[j]) || low[j]>127)) return (int)j;
        }
    }
    return 0;
}
static bool minor(View t) {
    if (t.size()<2) return false;
    bool paren=t.front()==L'（' || t.front()==L'(';
    size_t i=paren?1:0, a=i;
    while (i<t.size() && i<8 && numeral(t[i])) ++i;
    if (i==a || i==t.size()) return false;
    if (paren) return t[i]==L'）' || t[i]==L')';
    if (wcschr(L"、）)",t[i])) return true;
    if (!digit(t[0]) || !wcschr(L".．",t[i])) return false;
    if (i+1==t.size() || !digit(t[i+1])) return true;
    while (i<t.size() && (digit(t[i]) || wcschr(L".．",t[i]))) ++i;
    return i<t.size() && blank(t[i]);
}
static bool caption(View t) {
    if (t.empty()) return false;
    if (wcschr(L"图表例",t.front())) {
        t=trim(t.substr(1));
        return !t.empty() && numeral(t[0]);
    }
    if (t[0]>127) return false;
    auto low=lower_wide(std::wstring(t.substr(0,12)));
    return low.starts_with(L"fig. ") || low.starts_with(L"figure ") || low.starts_with(L"table ");
}
static bool folio(View t) {
    return !t.empty() && t.size()<=6 && std::all_of(t.begin(),t.end(),digit);
}
static bool short_title(View t) {
    return !t.empty() && t.size()<=64 && t.find_first_of(L"。！？!?；;\n")==View::npos &&
           t.find(L"..")==View::npos && t.find(L"……")==View::npos;
}
static View above(View s,int a) {
    while (a && blank(s[a-1])) --a;
    if (!a || s[--a]!=L'\n') return {};
    int i=a;
    while (i && a-i<80 && s[i-1]!=L'\n') --i;
    return trim(s.substr(i,a-i));
}
static TextSpan below(View s,int b) {
    int n=(int)s.size();
    while (b<n && blank(s[b])) ++b;
    if (b>=n || s[b++]!=L'\n') return {n,n};
    while (b<n && blank(s[b])) ++b;
    int j=b;
    while (j<n && j-b<160 && s[j]!=L'\n') ++j;
    return {b,j};
}
static bool same_block(View s,int a,int b) {
    int breaks=0;
    for (int i=a;i<b;++i) {
        if (s[i]==L'\n') ++breaks;
        else if (!blank(s[i])) return false;
    }
    return breaks<=1;
}
// A number at the end of a short heading sometimes belongs to the next
// subsection. Do not shift a matched numeral, decimal or prose citation.
static int heading_split(const PageMatches &p,int k) {
    const auto &r=p.sentences[k];
    View s=p.text, t=s.substr(r.begin,r.end-r.begin);
    if (t.size()<5 || t.size()>50 || (!minor(t) && !major(t)) ||
        !wcschr(L".．",t.back())) return r.end;
    int a=r.end-1;
    while (a>r.begin && digit(s[a-1])) --a;
    if (a==r.end-1 || r.end-a>3 || a<r.marks.back().second ||
        a<=r.begin+2 || s[a-1]<0x3400) return r.end;
    int j=r.end;
    while (j<(int)s.size() && blank(s[j])) ++j;
    return j<(int)s.size() && s[j]>=0x3400?a:r.end;
}
static int prefix_number(View s,int a) {
    int b=a;
    while (b && blank(s[b-1])) --b;
    if (!b || !wcschr(L".．",s[b-1])) return a;
    int j=b-1;
    while (j && digit(s[j-1])) --j;
    if (j==b-1 || b-j>4) return a;
    int i=j;
    while (i && blank(s[i-1])) --i;
    if (!i || wcschr(L"\n。！？!?",s[i-1])) return j;
    int l=i;
    while (l && i-l<50 && s[l-1]!=L'\n' && !wcschr(L"。！？!?",s[l-1])) --l;
    auto head=trim(s.substr(l,i-l));
    return (minor(head) || major(head)) && s[j-1]>=0x3400?j:a;
}
// Find the boundary between a heading and prose when the PDF producer has
// removed the newline. Require visual or textual evidence for a split.
static int title_end(const PageMatches &p,int a,int b,bool numbered) {
    View s=p.text;
    auto first=[&](const std::vector<int> &v) {
        auto it=std::lower_bound(v.begin(),v.end(),a+3);
        return it==v.end()?b:*it;
    };
    int cut=first(p.layout.smaller);
    if (numbered) cut=std::min(cut,first(p.layout.starts));
    if (cut<b && cut-a<=64 && short_title(s.substr(a,cut-a)) &&
        s.substr(a,cut-a).find_first_of(L"，；,。")==View::npos &&
        (numbered || a==0 || s[a-1]==L'\n')) return cut;
    if (!numbered || !p.layout.starts.empty()) return b;
    // Cache-only fallback: a repeated subject introducing a definition, or a
    // closed title quotation immediately followed by an introductory clause.
    for (int i=a+5;i<std::min(b-2,a+54);++i) {
        if (wcschr(L"，；。,",s[i-1])) break;
        if (s[i-1]==L'”' && (s.substr(i,2)==L"随着" || s.substr(i,2)==L"由于")) return i;
        if (s[i]!=L'是' && s[i]!=L'指') continue;
        for (int n=std::min(12,(i-a-2)/2);n>=3;--n)
            if (s.substr(a,i-n-a).find(s.substr(i-n,n))!=View::npos) return i-n;
    }
    return b;
}
static void describe(const PageMatches &p,int k,int &a,int &b,ResultRow &r) {
    View s=p.text;
    auto t=s.substr(a,b-a);
    auto prev=above(s,a);
    auto [next,end]=below(s,b);
    auto after=trim(s.substr(next,end-next));
    int m=major(t);
    bool numbered=m || minor(t);
    bool separate=(a==0 || s[a-1]==L'\n' || !prev.empty()) &&
                  (next<(int)s.size() || b==(int)s.size() || s[b]==L'\n');
    bool splitChapter=major(prev)>0 && major(prev)==(int)prev.size() && short_title(t);
    if (splitChapter && (!k || p.sentences[k-1].end<=prev.data()-s.data()))
        r.prefix=std::wstring(prev);
    bool running=a<80 && separate && (folio(after) || (folio(prev) && !splitChapter && m && !after.empty() && a<12));
    if (running && short_title(t) && !folio(t)) {
        r.isolated=true;
        r.prefix=L"页眉";
        return;
    }
    if (caption(t) || (separate && (folio(t) || t.find(L"……")!=View::npos || t.find(L"..")!=View::npos))) {
        r.isolated=true;
        return;
    }
    bool named=t==L"小结" || t==L"本章小结" || t==L"总结" || t==L"摘要" ||
               t==L"参考文献" || t==L"思考题" || t==L"引言" || t==L"结论" ||
               t==L"Abstract" || t==L"Introduction" || t==L"Summary" ||
               t==L"References" || t==L"Conclusion" || t.starts_with(L"附录");
    bool visual=separate && next<(int)s.size() && std::binary_search(p.layout.smaller.begin(),p.layout.smaller.end(),next);
    if (t.find(L".indd")!=View::npos || (t.size()>6 && t.find(L" . .")!=View::npos)) {
        r.isolated=true;
        return;
    }
    r.heading=splitChapter || numbered || named || (visual && short_title(t));
    r.standalone=r.heading && separate && short_title(t);
    if (r.standalone && m>0 && m==(int)t.size() && short_title(after) && !major(after) &&
        !minor(after) && !folio(after) && (k+1==(int)p.sentences.size() || p.sentences[k+1].begin>=end))
        b=end;
}
} // namespace passage

// Preserve one independently clickable row per original rank. These limits
// bound the whole card, not just adjacent pairs, so dense hits cannot chain.
static bool share_passage(const PageMatches &p,int first,int k,int prevEnd,int end,int lines) {
    auto &rows=p.sentences;
    auto &s=p.text;
    auto &prev=rows[k-1], &cur=rows[k];
    if (k-first>=3 || lines>7) return false;
    int start=rows[first].begin;
    if (prevEnd>prev.end || end>cur.end) {
        // Two entries of one compact table, with an explicit omission marker.
        return prevEnd>prev.end && end>cur.end && end-start<=220 &&
               compact_cells(s,start,end,4);
    }
    if (end-start>140 || cur.begin-prev.end>32) return false;
    int stops=0;
    for (int i=prev.end;i<cur.begin;++i) {
        if (s[i]==L'\n') return false;
        if (wcschr(L"。！？!?.．",s[i]) && ++stops>1) return false;
    }
    return true;
}

static void layout_excerpt(HDC dc,int width,const PageMatches &p,int k,bool grouped,ResultRow &r) {
    const auto &s=p.sentences[k];
    int begin=passage::prefix_number(p.text,s.begin),end=passage::heading_split(p,k);
    if (k && begin<p.sentences[k-1].end && passage::heading_split(p,k-1)!=begin) begin=s.begin;
    passage::describe(p,k,begin,end,r);
    r.excerptEnd=end;
    int pad=grouped?uipx(7):0;
    int available=std::max(1,width-pad);
    int prefix=r.prefix.empty()?0:text_width(dc,ui_font(14),r.prefix)+uipx(10);
    if (prefix>available/2) {r.prefix.clear(); prefix=0;}
    int split=r.standalone?end:passage::title_end(p,begin,end,r.heading);
    if (split<end) r.heading=true;
    auto append=[&](int a,int b,int w) {
        auto part=result_lines(dc,p.text,a,b,std::max(1,w),s.marks);
        r.lines.insert(r.lines.end(),part.begin(),part.end());
    };
    append(begin,split,available-prefix);
    if (r.heading && (split<end || r.standalone || end<s.end)) r.headingLines=(int)r.lines.size();
    if (split<end) append(split,end,available);
    for (int i=0;i<(int)r.lines.size();++i)
        if (r.lines[i].first<=s.marks.front().first && s.marks.front().first<r.lines[i].second) {r.focusLine=i;break;}
    if (r.standalone) {
        auto [a,b]=passage::below(p.text,end);
        if (a>=b || (k+1<(int)p.sentences.size() && p.sentences[k+1].begin<=a)) return;
        auto t=std::wstring_view(p.text).substr(a,b-a);
        if (passage::folio(t) || passage::caption(t) || passage::major(t) ||
            t.find(L".indd")!=std::wstring_view::npos || t.find(L"……")!=std::wstring_view::npos) return;
        if (k+1<(int)p.sentences.size()) b=std::min(b,p.sentences[k+1].begin);
        int j=a;
        while (j<b && !wcschr(L"。！？!?",p.text[j])) ++j;
        if (j<b) ++j;
        if (j<=a) return;
        r.contextStart=(int)r.lines.size();
        append(a,j,available-uipx(12));
        // Only illustrative context may be shortened, never a hit.
        if ((int)r.lines.size()>r.contextStart+3) {
            r.lines.resize(r.contextStart+3);
            auto &last=r.lines.back();
            auto clipped=result_lines(dc,p.text,last.first,last.second,std::max(1,available-uipx(32)),{});
            if (!clipped.empty()) last=clipped.front();
            r.clippedContext=true;
        }
        r.excerptEnd=r.lines.back().second;
    } else if (grouped && !r.heading && !r.isolated) {
        r.excerptEnd=next_cell(p,k);
        if (r.excerptEnd>s.end) {
            r.contextStart=(int)r.lines.size();
            append(s.end,r.excerptEnd,available-uipx(12));
        }
    }
}
static void term_links(HDC dc,HFONT font,int width,const SearchTerms &terms,const PageMatches &p,int base,ResultRow &r) {
    int indent=text_width(dc,font,L"本页")+uipx(9),x=indent,line=0;
    for (size_t i=0;i<p.termCounts.size();++i) {
        auto label=terms[i]+L" × "+std::to_wstring(p.termCounts[i]);
        int w=text_width(dc,font,label)+uipx(12);
        if (x+w>width) { ++line; x=indent; }
        if (line>=4 || x+w>width) {
            r.links.clear();
            r.pageSummary=L"本页含全部 "+std::to_wstring(terms.size())+L" 个词，共 "+std::to_wstring(p.sentences.size())+L" 处";
            return;
        }
        int source=p.termStarts[i];
        auto hit=std::lower_bound(p.sentences.begin(),p.sentences.end(),source,
            [](const SearchSentence &s,int offset){return s.end<=offset;});
        if (hit!=p.sentences.end()) r.links.push_back({x,w,base+(int)(hit-p.sentences.begin()),line,source,label});
        x+=w+uipx(5);
    }
    r.pageSummary=L"本页";
}

// Minimize card count within the proximity limits. Among equal partitions,
// favor distinct term coverage, then fewer isolated rows and smaller gaps.
// The small mask is only a tie breaker. Every term is matched and displayed.
static void group_passages(const PageMatches &p,int firstK,std::vector<ResultRow> &rows,int base,bool samePage) {
    using Score=std::tuple<int,int,int,int>;
    int n=(int)rows.size()-base;
    std::vector<Score> best(n+1);
    for (int i=n-1;i>=0;--i) {
        int lines=0,distance=0;
        unsigned long long mask=0;
        for (int j=i;j<std::min(n,i+3);++j) {
            auto &r=rows[base+j];
            int k=firstK+j;
            lines+=(int)r.lines.size();
            if (j>i) {
                int prevEnd=rows[base+j-1].excerptEnd;
                auto &prev=rows[base+j-1];
                if (prev.isolated || r.isolated) break;
                if (prev.standalone) {
                    // Keep title and lead together, without crossing another
                    // chapter, an intervening paragraph or the next section.
                    auto &cur=p.sentences[k];
                    auto title=std::wstring_view(p.text).substr(cur.begin,cur.end-cur.begin);
                    if (lines>10 || prev.contextStart>=0 || passage::major(title) ||
                        !passage::same_block(p.text,prevEnd,cur.begin)) break;
                } else if (!samePage || (r.heading && !(prev.heading && prevEnd<p.sentences[k-1].end)) || !share_passage(p,firstK+i,k,prevEnd,r.excerptEnd,lines)) break;
                distance+=p.sentences[k].begin-prevEnd;
            }
            mask|=p.sentences[k].termMask;
            auto [cards,diversity,singles,gap]=best[j+1];
            Score score{cards+1,diversity-std::popcount(mask),singles+(i==j),gap+distance};
            if (j==i || score<best[i]) {
                best[i]=score;
                rows[base+i].groupEnd=base+j;
            }
        }
    }
    for (int i=base;i<base+n;) {
        int last=rows[i].groupEnd;
        for (int j=i;j<=last;++j) {
            rows[j].groupStart=i;
            rows[j].groupEnd=last;
        }
        i=last+1;
    }
}

// Mouse scrolling only changes the active result once the old card has
// left the viewport. Page keys always choose a visible destination.
void ReaderWindow::alignResultToView(bool forward,bool force) {
    auto &st=resultsState;
    int start=(int)st.scroll, end=start+panelTrack.bottom-panelTrack.top;
    int best=-1, score=-1;
    for (auto &row:st.rows) {
        int visible=std::min(row.top+row.height,end)-std::max(row.top,start);
        if (visible<=0) continue;
        if (!force && st.selected>=row.first && st.selected<=row.last && visible>=std::min(row.height,uipx(24))) return;
        int value=visible==row.height ? INT_MAX : visible;
        if (value>score || (!forward && value==score)) {
            best=forward?row.first:row.last; score=value;
        }
    }
    if (best>=0) st.selected=best;
}

void ReaderWindow::navigateResults(WPARAM key) {
    auto &st=resultsState;
    if (hits.empty()) return;
    if (key==VK_RETURN) {
        if (st.selected>=0) chooseHit(st.selected,true);
        return;
    }
    if (key==VK_PRIOR || key==VK_NEXT || key==VK_END || key==VK_HOME) {
        if (GetUpdateRect(hwnd,nullptr,FALSE)) UpdateWindow(hwnd);
        int step=std::max<int>(1,panelTrack.bottom-panelTrack.top-uipx(24));
        int previous=st.selected;
        if (key==VK_HOME || key==VK_END) {
            scrollList(key==VK_HOME?0:panelMax);
            st.selected=key==VK_HOME?st.offset:st.offset+st.length-1;
        } else {
            double old=st.scroll;
            scrollList(old+(key==VK_NEXT?step:-step));
            if (old!=st.scroll) alignResultToView(key==VK_NEXT,true);
        }
        if (st.selected==previous) return;
    } else if (key==VK_DOWN || key==VK_UP) {
        st.browse();
        int next=std::clamp(st.selected+(key==VK_DOWN?1:-1),0,(int)hits.size()-1);
        if (next==st.selected) return;
        st.selected=next;
        st.offset=st.startFor(next);
        revealPanelRow=true;
    } else return;
    // No change to the PDF, highlights, toolbar or saved position.
    RECT dirty{panelRect.left+2,panelTrack.top,panelRect.right-2,panelRect.bottom-uipx(6)};
    InvalidateRect(hwnd,&dirty,FALSE);
}

void ReaderWindow::paintResults(HDC dc) {
    auto &state=resultsState;
    auto pr=panelRect;
    int left=pr.left+uipx(12),right=pr.right-uipx(18);
    int listTop=pr.top+uipx(46),listBottom=pr.bottom-uipx(43);
    int width=std::max(1,right-left-2*uipx(13));
    int lineH=uipx(23), space=uipx(8);
    HFONT body=ui_font(16),small=ui_font(14);
    const UINT center=DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX;
    if (searchKey.size()>1) {
        auto tab=[&](SearchScope scope,const wchar_t *label,int x) {
            RECT r{x,pr.top+uipx(7),x+uipx(75),pr.top+uipx(37)};
            bool active=scope==searchScope;
            fill_round(dc,r,uipx(7),active?RGB(36,85,75):C_FIELD);
            draw_text(dc,small,label,r,active?C_MINT:C_SUB,center);
            panelHits.push_back({r,[this,scope]() {
                if (scope==searchScope || searchKey.size()<2) return;
                searchScope=scope;
                startSearchScan();
            }});
        };
        tab(SearchScope::Any,L"任一词",right-uipx(274));
        tab(SearchScope::Sentence,L"同一句",right-uipx(195));
        tab(SearchScope::Page,L"同一页",right-uipx(116));
    }
    int first=state.offset, n=std::min(state.capacity(),std::max(0,(int)hits.size()-first));
    SaveDC(dc);
    SelectObject(dc,body);
    if (state.first!=first || state.length!=n || state.width!=width) {
        if (state.follow) revealPanelRow=true;
        int anchor=-1, anchorY=0;
        if (state.first==first && !revealPanelRow) for (auto &old:state.rows)
            if (old.top+old.height>state.scroll) { anchor=old.first; anchorY=old.top-(int)state.scroll; break; }
        state.rows.clear(); state.content=0;
        state.width=width; state.first=first; state.length=n;
        const bool grouped=searchScope==SearchScope::Page && searchKey.size()>1;
        for (int i=first;i<first+n;) {
            auto [page,k]=hits[i];
            const auto &p=searchPages[page];
            int base=(int)state.rows.size(),firstK=k;
            do {
                int j=i+1;
                while (j<first+n && hits[j]==hits[i]) ++j;
                k=hits[i].second;
                const auto &s=p.sentences[k];
                int row=(int)state.rows.size();
                ResultRow r{i,j-1,0,0,{}};
                r.groupStart=r.groupEnd=row;
                layout_excerpt(dc,width,p,k,grouped,r);
                if (grouped && row==base) term_links(dc,small,width,searchKey,p,searchRanges.at(page).first,r);
                if (grouped && row!=base)
                    r.omitted=p.text.find_first_not_of(L" \t\r\n",state.rows.back().excerptEnd)<(size_t)s.begin && state.rows.back().excerptEnd>=p.sentences[k-1].end;
                state.rows.push_back(std::move(r));
                i=j;
            } while (i<first+n && hits[i].first==page);
            group_passages(p,firstK,state.rows,base,grouped);
        }
        for (int i=0;i<(int)state.rows.size();++i) {
            auto &r=state.rows[i];
            if (i==r.groupStart) r.omitted=false;
            r.bodyTop=i==r.groupStart?uipx(32)+(r.pageSummary.empty()?0:uipx(22)):uipx(r.omitted?18:5);
            if (!r.links.empty()) r.bodyTop+=r.links.back().line*uipx(23);
            r.top=state.content;
            if (r.first==anchor) state.scroll=r.top-anchorY;
            r.height=r.bodyTop+lineH*(int)r.lines.size()+(i==r.groupEnd?uipx(12):0);
            state.content+=r.height+(i==r.groupEnd?space:0);
        }
    }
    int viewport=std::max(1,listBottom-listTop);
    if (state.viewport!=viewport) { state.viewport=viewport; revealPanelRow=true; }
    if (revealPanelRow) for (auto &r:state.rows) if (state.selected>=r.first && state.selected<=r.last) {
        int a=state.rows[r.groupStart].top;
        auto &last=state.rows[r.groupEnd];
        int height=last.top+last.height-a;
        if (height>listBottom-listTop) { a=r.top; height=r.height; }
        if (height>viewport) {
            int line=r.focusLine,source=-1;
            if (state.linkRank==state.selected) source=state.linkSource;
            else if (searchKey.size()==1) {
                auto [page,k]=hits[state.selected];
                auto &m=searchPages[page].sentences[k].marks;
                int index=state.selected-searchRanges.at(page).first;
                for (int i=0;i<k;++i) index-=(int)searchPages[page].sentences[i].marks.size();
                if (index>=0 && index<(int)m.size()) source=m[index].first;
            }
            if (source>=0) for (int j=0;j<(int)r.lines.size();++j)
                if (r.lines[j].first<=source && source<r.lines[j].second) {line=j;break;}
            a=r.top+r.bodyTop+line*lineH;
            height=lineH;
        }
        int room=std::max(0,viewport-height);
        if (state.follow) { state.scroll=a-room/2; break; }
        int margin=std::min(room/3,uipx(25));
        if (state.scroll==0 && a>room) state.scroll=a-room*.35;
        state.scroll=std::clamp(state.scroll,double(a-room+margin),double(a-margin));
        break;
    }
    layoutList(listTop,listBottom,std::max(0,state.content-space));
    IntersectClipRect(dc,left,listTop,right,listBottom);
    for (auto &r:state.rows) {
        auto &firstRow=state.rows[r.groupStart], &lastRow=state.rows[r.groupEnd];
        int top=listTop+r.top-(int)state.scroll, bottom=top+r.height;
        int cardBottom=listTop+lastRow.top+lastRow.height-(int)state.scroll;
        if (cardBottom<=listTop || top>=listBottom) continue;
        auto [page,k]=hits[r.first];
        auto &p=searchPages[page];
        auto &s=p.sentences[k];
        bool focus=r.first<=state.selected && state.selected<=r.last;
        if (hitPending.size()<4 && !hitPages.count(page) && !fastDrag && !panelScrolling)
            requestBoxes(page);
        int x0=left+uipx(13);
        if (&r==&firstRow) {
            bool active=firstRow.first<=state.selected && state.selected<=lastRow.last;
            RECT card{left,top,right,cardBottom};
            round_box(dc,card,uipx(10),active?RGB(32,64,61):RGB(38,47,57),active?RGB(81,179,153):RGB(57,69,81));
            RECT head{x0,top+uipx(5),right-uipx(13),top+uipx(30)};
            auto rank=L"第 "+std::to_wstring(r.first+1);
            if (lastRow.last>r.first) rank+=L"–"+std::to_wstring(lastRow.last+1);
            rank+=L" 处";
            auto location=L"PDF "+std::to_wstring(page+1);
            if (page<(int)labels.size() && labels[page]>0) location+=L"   ·   印刷 "+std::to_wstring(labels[page]);
            draw_text(dc,small,location,head,C_SUB,DT_RIGHT|DT_SINGLELINE|DT_VCENTER);
            head.right-=text_width(dc,small,location)+uipx(6);
            if (active && lastRow.last>r.first) {
                auto full=rank+L"   ·   当前 "+std::to_wstring(state.selected+1);
                if (text_width(dc,small,full)<=head.right-head.left) rank=full;
            }
            draw_text(dc,small,rank,head,active?C_MINT:C_SUB,DT_LEFT|DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS);
            if (!r.pageSummary.empty())
                draw_text(dc,small,r.pageSummary,{x0,top+uipx(29),right-uipx(13),top+uipx(51)},C_MINT,DT_SINGLELINE|DT_VCENTER|DT_NOPREFIX|DT_END_ELLIPSIS);
        }
        if (bottom<=listTop) continue;
        int y0=top+r.bodyTop;
        if (r.omitted) draw_text(dc,small,L"…",{x0,top,right-uipx(13),y0},C_SUB,center);
        if ((searchScope==SearchScope::Page && searchKey.size()>1) || &firstRow!=&lastRow) {
            if (focus && &firstRow!=&lastRow)
                fill_round(dc,{x0-uipx(2),y0+uipx(2),x0+uipx(1),y0+(int)r.lines.size()*lineH-uipx(2)},uipx(2),C_MINT);
            if (searchScope==SearchScope::Page) x0+=uipx(7);
        }
        int prefixWidth=0;
        if (!r.prefix.empty()) {
            prefixWidth=text_width(dc,small,r.prefix)+uipx(10);
            draw_text(dc,small,r.prefix,{x0,y0,x0+prefixWidth,y0+lineH},C_SUB);
        }
        int lineIndex=0;
        auto mark=s.marks.begin();
        for (auto [a,b]:r.lines) {
            bool context=r.contextStart>=0 && lineIndex>=r.contextStart;
            ++lineIndex;
            if (y0>=listBottom) break;
            if (y0+lineH>listTop) {
                int pen=x0+(context?uipx(12):0)+(lineIndex==1?prefixWidth:0);
                auto run=[&](int end,bool lit) {
                    if (end<=a) return;
                    SIZE sz{};
                    GetTextExtentPoint32W(dc,p.text.data()+a,end-a,&sz);
                    SetBkMode(dc,lit?OPAQUE:TRANSPARENT);
                    SetBkColor(dc,RGB(255,217,118));
                    SetTextColor(dc,lit?RGB(39,34,22):context?C_SUB:lineIndex<=r.headingLines?C_MINT:C_FG);
                    TextOutW(dc,pen,y0+(lineH-sz.cy)/2,p.text.data()+a,end-a);
                    pen+=sz.cx; a=end;
                };
                while (mark!=s.marks.end() && mark->second<=a) ++mark;
                while (mark!=s.marks.end() && mark->first<b) {
                    run(mark->first,false);
                    run(std::min(b,mark->second),true);
                    if (mark->second>b) break;
                    ++mark;
                }
                run(b,false);
                if (r.clippedContext && lineIndex==(int)r.lines.size())
                    draw_text(dc,body,L"…",{pen,y0,right-uipx(5),y0+lineH},C_SUB);
                SetBkMode(dc,TRANSPARENT);
            }
            y0+=lineH;
        }
        int target=focus?state.selected:r.first;
        panelHits.push_back({{left,std::max(top,listTop),right,std::min(bottom,listBottom)},[this,target](){chooseHit(target,true);}});
        for (const auto &link:r.links) {
            int x=left+uipx(13)+link.x;
            int y=top+link.line*uipx(23);
            RECT box{x,y+uipx(29),x+link.w,y+uipx(50)};
            fill_round(dc,box,uipx(5),RGB(35,82,76));
            draw_text(dc,small,link.label,box,C_MINT,center);
            box.top=std::max<LONG>(box.top,listTop); box.bottom=std::min<LONG>(box.bottom,listBottom);
            if (box.bottom>box.top) panelHits.push_back({box,[this,at=link.target,source=link.source]() {
                if (at<0 || at>=(int)hits.size()) return;
                resultsState.browse();
                resultsState.linkRank=at; resultsState.linkSource=source;
                resultsState.selected=at; resultsState.offset=resultsState.startFor(at);
                revealPanelRow=true;
                InvalidateRect(hwnd,&panelRect,FALSE);
            }});
        }
    }
    RestoreDC(dc,-1);
    if (hits.empty()) {
        auto msg=searchKey.empty()?L"输入关键词，用空格分隔多个词":searching?L"正在搜索…":
            searchScope!=SearchScope::Any?L"没有符合条件的结果，试试「任一词」":L"没有匹配结果";
        draw_text(dc,body,msg,{left,listTop,right,listTop+uipx(72)},C_SUB,center);
    }
    auto group=[&](int x,int start,const wchar_t *label) {
        RECT r{x,pr.bottom-uipx(37),x+uipx(74),pr.bottom-uipx(7)};
        fill_round(dc,r,uipx(6),RGB(37,85,76));
        draw_text(dc,small,label,r,C_MINT,center);
        panelHits.push_back({r,[this,start]() {
            resultsState.browse();
            resultsState.offset=resultsState.selected=start;
            resultsState.scroll=0; InvalidateRect(hwnd,&panelRect,FALSE);
        }});
    };
    if (first>0) group(left,state.startFor(first-1),L"上一组");
    if (first+n<(int)hits.size()) group(right-uipx(74),first+n,L"下一组");
    std::wstring summary=n?std::to_wstring(first+1)+L"–"+std::to_wstring(first+n)+L"  /  "+std::to_wstring(hits.size()):searchKey.empty()?L"空格分词，匹配任一词":L"";
    draw_text(dc,small,summary,{left,listBottom,right,pr.bottom},C_SUB,center);
}
