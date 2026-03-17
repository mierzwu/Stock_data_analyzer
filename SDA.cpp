// g++ -std=c++17 -o SDA SDA.cpp -lcurl
#include <iostream>
#include <string>
#include <vector>
#include <map>
#include <ctime>
#include <sstream>
#include <iomanip>
#include <algorithm>
#include <fstream>
#include <cstring>
#include <curl/curl.h>

using namespace std;

static size_t writeCb(void* p, size_t s, size_t n, string* out) {
    out->append((char*)p, s * n);
    return s * n;
}

string httpGet(const string& url) {
    string resp;
    CURL* c = curl_easy_init();
    if (!c) return resp;
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, writeCb);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &resp);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "Mozilla/5.0");
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 30L);
    curl_easy_perform(c);
    curl_easy_cleanup(c);
    return resp;
}

struct ETF { vector<string> dates; vector<double> prices; };

// Prosty parser JSON – wyciaga tablice liczb/null z klucza w stringu
vector<double> jsonArray(const string& json, const string& key) {
    vector<double> v;
    string pat = "\"" + key + "\":[";
    auto pos = json.find(pat);
    if (pos == string::npos) return v;
    pos += pat.size();
    while (pos < json.size() && json[pos] != ']') {
        if (json[pos]==',' || isspace(json[pos])) { pos++; continue; }
        if (json[pos]=='[' || json[pos]=='{') {
            // skip nested structure
            int depth=1; pos++;
            char open=json[pos-1], close=(open=='['?']':'}');
            while(pos<json.size()&&depth>0){if(json[pos]==open)depth++;else if(json[pos]==close)depth--;pos++;}
            continue;
        }
        if (json.substr(pos,4)=="null") { v.push_back(0); pos+=4; continue; }
        char* end;
        double val = strtod(json.c_str()+pos, &end);
        if (end == json.c_str()+pos) { pos++; continue; } // skip unparseable char
        v.push_back(val);
        pos = end - json.c_str();
    }
    return v;
}

ETF fetchYahoo(const string& ticker, time_t t1, time_t t2) {
    ETF d;
    ostringstream u;
    u << "https://query1.finance.yahoo.com/v8/finance/chart/" << ticker
      << "?period1=" << t1 << "&period2=" << t2 << "&interval=1d";
    string json = httpGet(u.str());
    if (json.empty()) return d;

    // wyciagnij timestamps i close/adjclose
    vector<double> ts = jsonArray(json, "timestamp");
    vector<double> adj = jsonArray(json, "adjclose");
    if (adj.empty()) adj = jsonArray(json, "close");
    if (ts.empty() || adj.empty()) return d;

    size_t n = min(ts.size(), adj.size());
    for (size_t i = 0; i < n; i++) {
        if (adj[i] == 0) continue; // pomijamy null
        time_t t = (time_t)ts[i];
        struct tm tm;
        gmtime_r(&t, &tm);
        char buf[16];
        strftime(buf, sizeof(buf), "%Y-%m-%d", &tm);
        d.dates.push_back(buf);
        d.prices.push_back(adj[i]);
    }
    return d;
}

string nick(const string& t) { auto p=t.rfind('.'); return p!=string::npos?t.substr(0,p):t; }

int main() {
    curl_global_init(CURL_GLOBAL_DEFAULT);

    vector<string> tickers = {"EIMI.L","IWDA.L","CBU0.L","IB01.L"};
    time_t now = time(nullptr), ago = now - 365*86400;

    map<string, ETF> data;
    map<string, vector<double>> rets;

    for (auto& t : tickers) {
        cout << "Pobieram: " << t << " ... " << flush;
        ETF e = fetchYahoo(t, ago, now);
        cout << e.prices.size() << " wierszy" << endl;
        if (e.prices.empty()) continue;
        double base = e.prices[0];
        vector<double> r;
        for (double p : e.prices) r.push_back((p/base-1)*100);
        rets[t] = r;
        data[t] = move(e);
    }

    if (data.empty()) { cerr << "Brak danych.\n"; curl_global_cleanup(); return 1; }

    // tabelka
    vector<pair<string,double>> tab;
    for (auto& t : tickers)
        if (rets.count(t) && !rets[t].empty())
            tab.push_back({nick(t), rets[t].back()});
    sort(tab.begin(), tab.end(), [](auto& a, auto& b){ return a.second>b.second; });

    cout << "\nSkumulowana stopa zwrotu:\n";
    ostringstream ts;
    for (auto& [n,v] : tab) {
        cout << left << setw(8) << n << fixed << setprecision(2) << v << " %\n";
        ts   << left << setw(8) << n << fixed << setprecision(2) << v << " %\n";
    }

    // gnuplot
    for (auto& t : tickers) {
        if (!data.count(t)) continue;
        ofstream f(nick(t)+"_ret.csv");
        for (size_t i=0; i<data[t].dates.size(); i++)
            f << data[t].dates[i] << "," << rets[t][i] << "\n";
    }
    {
        ofstream gp("plot.gp");
        gp << "set terminal png size 1200,600\nset output 'wykres.png'\n"
           << "set title 'Skumulowana stopa zwrotu ETF (Londyn)'\n"
           << "set xlabel 'Miesiac'\nset ylabel 'Stopa zwrotu [%]'\n"
           << "set xdata time\nset timefmt '%Y-%m-%d'\nset format x '%b %Y'\n"
           << "set format y '%.1f%%'\nset grid\nset datafile separator ','\nplot ";
        for (size_t i=0; i<tickers.size(); i++) {
            if (i) gp << ", ";
            gp << "'" << nick(tickers[i]) << "_ret.csv' using 1:2 w lines lw 2 t '"
               << nick(tickers[i]) << "'";
        }
        gp << "\n";
    }
    if (system("gnuplot plot.gp")==0) cout << "Wykres: wykres.png\n";

    // e-mail (SMTP przez libcurl)
    string SMTP_SERVER="", SMTP_USER="", SMTP_PASS="", RCPT1="", RCPT2="";
    int SMTP_PORT=587;

    if (!SMTP_SERVER.empty() && !SMTP_USER.empty()) {
        string body = "Wykres w zalaczniku.\n\n" + ts.str();

        // base64 encode wykres.png
        string b64;
        { ifstream f("wykres.png",ios::binary); if(f){ ostringstream ss; ss<<f.rdbuf(); string raw=ss.str();
          static const char T[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
          string enc; int v=0,b=-6; auto*d=(const unsigned char*)raw.data();
          for(size_t i=0;i<raw.size();i++){v=(v<<8)+d[i];b+=8;while(b>=0){enc+=T[(v>>b)&0x3F];b-=6;}}
          if(b>-6) enc+=T[((v<<8)>>(b+8))&0x3F]; while(enc.size()%4) enc+='=';
          for(size_t i=0;i<enc.size();i+=76) b64+=enc.substr(i,76)+"\r\n";
        }}

        string bnd="--=_SDA_bnd";
        ostringstream msg;
        msg<<"From: "<<SMTP_USER<<"\r\nTo: "<<RCPT1<<","<<RCPT2
           <<"\r\nSubject: Podsumowanie ETF\r\nMIME-Version: 1.0\r\n"
           <<"Content-Type: multipart/mixed; boundary=\""<<bnd<<"\"\r\n\r\n"
           <<"--"<<bnd<<"\r\nContent-Type: text/plain; charset=UTF-8\r\n\r\n"<<body<<"\r\n";
        if(!b64.empty())
          msg<<"--"<<bnd<<"\r\nContent-Type: image/png\r\n"
             <<"Content-Disposition: attachment; filename=\"wykres.png\"\r\n"
             <<"Content-Transfer-Encoding: base64\r\n\r\n"<<b64<<"\r\n";
        msg<<"--"<<bnd<<"--\r\n";

        string payload=msg.str();
        struct US { const string* d; size_t o; } us{&payload,0};
        auto readCb=[](char*p,size_t s,size_t n,void*u)->size_t{
            auto*x=(US*)u; size_t r=min(s*n,x->d->size()-x->o);
            memcpy(p,x->d->c_str()+x->o,r); x->o+=r; return r;};

        CURL* c=curl_easy_init();
        ostringstream su; su<<"smtp://"<<SMTP_SERVER<<":"<<SMTP_PORT;
        curl_easy_setopt(c,CURLOPT_URL,su.str().c_str());
        curl_easy_setopt(c,CURLOPT_USE_SSL,(long)CURLUSESSL_ALL);
        curl_easy_setopt(c,CURLOPT_USERNAME,SMTP_USER.c_str());
        curl_easy_setopt(c,CURLOPT_PASSWORD,SMTP_PASS.c_str());
        curl_easy_setopt(c,CURLOPT_MAIL_FROM,SMTP_USER.c_str());
        curl_slist* rc=nullptr;
        rc=curl_slist_append(rc,RCPT1.c_str());
        rc=curl_slist_append(rc,RCPT2.c_str());
        curl_easy_setopt(c,CURLOPT_MAIL_RCPT,rc);
        curl_easy_setopt(c,CURLOPT_READFUNCTION,+readCb);
        curl_easy_setopt(c,CURLOPT_READDATA,&us);
        curl_easy_setopt(c,CURLOPT_UPLOAD,1L);
        if(curl_easy_perform(c)==CURLE_OK) cout<<"E-mail wyslany.\n";
        curl_slist_free_all(rc);
        curl_easy_cleanup(c);
    }

    curl_global_cleanup();
}
