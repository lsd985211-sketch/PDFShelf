// Included by pdf.cpp. Classify once on the text-layer worker. Do not reorder
// the lines, remove any glyphs, or change the separate full-text search index.
namespace table_selection {
struct Rule { double x, r, y; };
struct Row {
    double y, h;
    std::vector<PdfLine*> cells;
};

// Publishers often stroke each cell separately, even for a three-rule table.
static std::vector<Rule> rules(fz_stext_page *page, double w, double h) {
    std::vector<Rule> strokes, joined;
    for (auto b=page->first_block; b; b=b->next) {
        if (b->type!=FZ_STEXT_BLOCK_VECTOR) continue;
        auto r=b->bbox;
        if (r.x1-r.x0<5 || r.y1<0 || r.y0>h || r.x1<0 || r.x0>w) continue;
        if (r.y1-r.y0<=2.5) strokes.push_back({r.x0,r.x1,(r.y0+r.y1)/2});
        else if ((b->u.v.flags & FZ_STEXT_VECTOR_IS_RECTANGLE) &&
                 (b->u.v.flags & FZ_STEXT_VECTOR_IS_STROKED)) {
            strokes.push_back({r.x0,r.x1,r.y0});
            strokes.push_back({r.x0,r.x1,r.y1});
        }
        if (strokes.size()>4096) return {}; // complex illustrations
    }
    std::sort(strokes.begin(),strokes.end(),[](auto a,auto b){return a.y<b.y;});
    for (auto a=strokes.begin(); a!=strokes.end();) {
        auto end=a+1;
        while (end!=strokes.end() && end->y-a->y<=1.5) ++end;
        std::sort(a,end,[](auto x,auto y){return x.x<y.x;});
        Rule line=*a;
        for (auto p=a+1; p!=end; ++p) {
            if (p->x<=line.r+2) line.r=std::max(line.r,p->r);
            else { if (line.r-line.x>w*.20) joined.push_back(line); line=*p; }
        }
        if (line.r-line.x>w*.20) joined.push_back(line);
        a=end;
    }
    return joined;
}

static bool title(const Row &row) {
    for (auto *c:row.cells) {
        auto s=lower_wide(to_wide(trim_text(c->text)));
        size_t k=s.starts_with(L"表")?1:s.starts_with(L"续表")?2:s.starts_with(L"table")?5:0;
        if (!k) continue;
        while (k<s.size() && is_space_cp(s[k])) ++k;
        if (s==L"续表" || (k<s.size() && ((s[k]>='0' && s[k]<='9') || (s[k]>=L'０' && s[k]<=L'９')))) return true;
    }
    return false;
}

static void mark(std::vector<PdfLine> &lines, fz_stext_page *page, double w, double h) {
    if (lines.size()<4 || lines.size()>3000) return;
    std::vector<PdfLine*> order;
    for (auto &l:lines) if (!trim_text(l.text).empty()) order.push_back(&l);
    auto mid=[](auto *l){return (l->y+l->b)*.5;};
    std::sort(order.begin(),order.end(),[&](auto a,auto b){return mid(a)<mid(b);});
    std::vector<Row> rows;
    for (auto l:order) {
        double y=mid(l)*h, height=l->size*h;
        if (rows.empty() || y-rows.back().y>.40*std::min(height,rows.back().h))
            rows.push_back({y,height,{}});
        rows.back().cells.push_back(l);
    }
    int split=0;
    for (auto &row:rows) {
        std::sort(row.cells.begin(),row.cells.end(),[](auto a,auto b){return a->x<b->x;});
        if (row.cells.size()>=2) ++split;
    }
    if (split<2) return;
    int id=0;
    auto inside=[&](PdfLine *c,const Rule &r){return c->x*w>=r.x-3 && c->r*w<=r.r+3;};
    auto bars=rules(page,w,h);
    // Require a top, header separator and bottom sharing both edges. Never
    // classify an isolated underline or a paragraph merely mentioning a table.
    for (size_t i=0;i<bars.size() && bars.size()<=256;++i) {
        auto top=bars[i];
        std::vector<double> ys{top.y};
        for (size_t j=i+1;j<bars.size();++j) {
            auto r=bars[j];
            if (std::abs(r.x-top.x)<=3 && std::abs(r.r-top.r)<=3 && r.y>ys.back()+3) ys.push_back(r.y);
        }
        if (ys.size()<3) continue;
        int first=0;
        while (first<(int)rows.size() && rows[first].y<top.y) ++first;
        if (first==(int)rows.size()) continue;
        bool caption=first>0 && top.y-rows[first-1].y<2.1*rows[first-1].h && title(rows[first-1]);
        if (rows[first].y-top.y>2.5*rows[first].h || ys[1]-top.y>6*rows[first].h) continue;
        int multi=0, last=first;
        double bottom=0;
        for (size_t j=1;j<ys.size();++j) {
            int begin=last;
            bool prose=false;
            while (last<(int)rows.size() && rows[last].y<ys[j]) {
                const auto &row=rows[last++];
                int n=0;
                double right=-1e9;
                for (auto c:row.cells) if (inside(c,top)) {
                    if (c->table) { prose=true; break; }
                    if (c->x*w-right>row.h*.45) ++n;
                    right=c->r*w;
                }
                if (n>=2) ++multi;
                if (!caption && n==1 && right>top.r-row.h && row.cells.front()->x*w<top.x+row.h) prose=true;
            }
            if (last==begin || prose || rows[begin].y-ys[j-1]>3*rows[begin].h ||
                ys[j]-rows[last-1].y>3*rows[last-1].h) break;
            if (j>=2 && multi>=2) bottom=ys[j];
            if (last<(int)rows.size() && title(rows[last])) break;
        }
        if (!bottom) continue;
        ++id;
        for (int j=first-int(caption);j<(int)rows.size() && rows[j].y<bottom;++j)
            for (auto c:rows[j].cells) if (inside(c,top)) c->table=id;
    }
    // Unruled rows need a numbered title, or stronger evidence: three
    // aligned columns with repeated numeric cells. Two-column prose stays.
    for (size_t i=0;i<rows.size();++i) {
        const auto &head=rows[i];
        if (head.cells.size()<2 || head.cells.front()->table) continue;
        bool caption=i>0 && head.y-rows[i-1].y<3*head.h && title(rows[i-1]) &&
            !rows[i-1].cells.front()->table;
        if (!caption && head.cells.size()<3) continue;
        int numeric=0;
        size_t j=i;
        for (;j<rows.size();++j) {
            const auto &row=rows[j];
            if (row.cells.size()!=head.cells.size() || (j>i && row.y-rows[j-1].y>(head.cells.size()>=3 ? 3.15 : 2.6)*head.h)) break;
            bool match=true;
            int numbers=0;
            for (size_t k=0;k<row.cells.size();++k) {
                auto a=head.cells[k], b=row.cells[k];
                double delta=std::min({std::abs(a->x-b->x),std::abs(a->r-b->r),std::abs(a->x+a->r-b->x-b->r)*.5});
                if (b->table || delta*w>head.h || (k && (b->x-row.cells[k-1]->r)*w<.7*head.h)) {match=false;break;}
                if (k && b->text.find_first_of("0123456789")!=std::string::npos &&
                    b->text.find_first_not_of(" 0123456789+-.,%") == std::string::npos) ++numbers;
            }
            if (!match) break;
            numeric+=numbers>=2;
        }
        if (j-i<(caption && head.cells.size()>=3 ? 2u : 3u) || (!caption && numeric<2)) continue;
        // With no caption, a series of titles followed by years and prices
        // is too ambiguous. Require compact labels for widely spaced rows.
        if (!caption && (rows[j-1].y-head.y)/(j-i-1)>2.6*head.h) {
            bool prose=false;
            for (size_t k=i;k<j;++k) {
                auto first=rows[k].cells.front();
                if ((first->r-first->x)*w>6*head.h) prose=true;
            }
            if (prose) continue;
        }
        ++id;
        for (size_t n=i-caption;n<j;++n) for (auto c:rows[n].cells) c->table=id;
        i=j-1;
    }
}
} // namespace table_selection
