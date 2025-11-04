/* $begin tinymain */
/*
 * tiny.c - A simple, iterative HTTP/1.0 Web server that uses the
 *     GET method to serve static and dynamic content.
 *
 * Updated 11/2019 droh
 *   - Fixed sprintf() aliasing issue in serve_static(), and clienterror().
 */
#include "csapp.h"

void doit(int fd);                                                                  // 클라이언트 요청 하나를 처리 (정적/동적 구분 → 응답 전송)
void read_requesthdrs(rio_t *rp);                                                   // HTTP 요청 헤더를 한 줄씩 읽고 버림
int parse_uri(char *uri, char *filename, char *cgiargs);                            // URI 분석 → 정적/동적 판단 + 경로 추출
void serve_static(int fd, char *filename, int filesize);                            // 정적 파일을 읽어 클라이언트에 보냄
void get_filetype(char *filename, char *filetype);                                  // 파일 확장자로 MIME 타입 결정
void serve_dynamic(int fd, char *filename, char *cgiargs);                          // CGI 프로그램 실행 결과를 전달
void clienterror(int fd, char *cause, char *errnum, char *shortmsg, char *longmsg); // 오류 응답 페이지 생성

int main(int argc, char **argv)
{
  int listenfd, connfd;                  // 서버용 리슨 소켓, 클라이언트 연결 소켓
  char hostname[MAXLINE], port[MAXLINE]; // 클라이언트 호스트명, 포트 번호 저장용 버퍼
  socklen_t clientlen;                   // 클라이언트 주소 길이
  struct sockaddr_storage clientaddr;    // 클라이언트 주소 구조체 (IPv4/IPv6 모두 호환)

  if (argc != 2)
  { // 포트 번호 인자로 전달됐는지 확인
    fprintf(stderr, "usage: %s <port>\n", argv[0]);
    exit(1);
  }

  listenfd = Open_listenfd(argv[1]); // 지정된 포트로 리슨 소켓 생성 (socket + bind + listen 포함)

  while (1)
  { // 서버는 계속 반복하면서 클라이언트 요청 수락
    clientlen = sizeof(clientaddr);
    connfd = Accept(listenfd, (SA *)&clientaddr, &clientlen); // 클라이언트 연결 수락 → 새 소켓(connfd) 반환

    Getnameinfo((SA *)&clientaddr, clientlen, hostname, MAXLINE,
                port, MAXLINE, 0);                                 // 접속한 클라이언트의 호스트명/포트번호를 문자열로 변환
    printf("Accepted connection from (%s, %s)\n", hostname, port); // 접속 로그 출력

    doit(connfd);  // 연결된 클라이언트의 HTTP 요청 처리 (한 번만 수행)
    Close(connfd); // 처리 끝나면 연결 소켓 닫음 (리소스 해제)
  }
}

void doit(int fd)
{
  int is_static;                                                      // 정적 파일인지 동적 파일인지 구분용 플래그
  struct stat sbuf;                                                   // 파일 상태 정보 저장용 (크기, 권한 등)
  char buf[MAXLINE], method[MAXLINE], uri[MAXLINE], version[MAXLINE]; // 요청 라인 저장용
  char filename[MAXLINE], cgiargs[MAXLINE];                           // 파일 이름, CGI 인자 저장
  rio_t rio;                                                          // 버퍼링 입출력 구조체 (Robust I/O)

  /* 1. 요청 라인과 헤더 읽기 */
  Rio_readinitb(&rio, fd);           // rio 구조체 초기화 (fd를 내부 버퍼에 연결)
  Rio_readlineb(&rio, buf, MAXLINE); // 요청 라인(예: "GET /index.html HTTP/1.0") 읽기
  printf("Request headers:\n");
  printf("%s", buf);
  sscanf(buf, "%s %s %s", method, uri, version); // 요청 라인에서 method, uri, version 추출

  if (strcasecmp(method, "GET"))
  { // GET 요청이 아니면 (예: POST 등)
    clienterror(fd, method, "501", "Not implemented",
                "Tiny does not implement this method"); // 501 오류 전송
    return;                                             // 처리 중단
  }
  read_requesthdrs(&rio); // 나머지 요청 헤더 부분 읽고 버림

  /* 2. URI 파싱 (정적/동적 구분) */
  is_static = parse_uri(uri, filename, cgiargs); // 정적 or 동적 판단, 파일명/인자 추출
  if (stat(filename, &sbuf) < 0)
  { // 파일 존재 여부 확인 (없으면 -1 반환)
    clienterror(fd, filename, "404", "Not found",
                "Tiny couldn’t find this file"); // 404 오류 응답
    return;
  }

  /* 3. 정적 콘텐츠 처리 */
  if (is_static)
  { // 정적 파일 요청일 경우
    if (!(S_ISREG(sbuf.st_mode)) || !(S_IRUSR & sbuf.st_mode))
    {
      clienterror(fd, filename, "403", "Forbidden",
                  "Tiny couldn’t read the file"); // 일반 파일 아님 or 읽기권한 없음
      return;
    }
    serve_static(fd, filename, sbuf.st_size); // 파일 내용을 클라이언트로 전송
  }

  /* 4. 동적 콘텐츠 처리 (CGI 실행) */
  else
  { // CGI 프로그램 요청일 경우
    if (!(S_ISREG(sbuf.st_mode)) || !(S_IXUSR & sbuf.st_mode))
    {
      clienterror(fd, filename, "403", "Forbidden",
                  "Tiny couldn’t run the CGI program"); // 실행 권한 없음
      return;
    }
    serve_dynamic(fd, filename, cgiargs); // CGI 실행 → 결과 전송
  }
}

void clienterror(int fd, char *cause, char *errnum,
                 char *shortmsg, char *longmsg)
{
  char buf[MAXLINE], body[MAXBUF];

  /* 1) 응답 본문(HTML) 생성 */
  /* 간단한 에러 페이지를 body 버퍼에 누적해서 만듦 */
  sprintf(body, "<html><title>Tiny Error</title>");              // HTML 시작
  sprintf(body, "%s<body bgcolor=\"ffffff\">\r\n", body);        // 배경색
  sprintf(body, "%s%s: %s\r\n", body, errnum, shortmsg);         // 상태 코드 + 짧은 메시지
  sprintf(body, "%s<p>%s: %s\r\n", body, longmsg, cause);        // 자세한 설명 + 원인
  sprintf(body, "%s<hr><em>The Tiny Web server</em>\r\n", body); // footer

  /* 2) HTTP 응답 헤더 + 본문 전송 */
  sprintf(buf, "HTTP/1.0 %s %s\r\n", errnum, shortmsg); // 상태 라인
  Rio_writen(fd, buf, strlen(buf));
  sprintf(buf, "Content-type: text/html\r\n"); // 콘텐츠 타입
  Rio_writen(fd, buf, strlen(buf));
  sprintf(buf, "Content-length: %d\r\n\r\n", (int)strlen(body)); // 콘텐츠 길이 + 빈 줄
  Rio_writen(fd, buf, strlen(buf));
  Rio_writen(fd, body, strlen(body)); // 본문 전송
}

void read_requesthdrs(rio_t *rp)
{
  char buf[MAXLINE];

  /* 1) 요청 헤더 한 줄 읽기 */
  Rio_readlineb(rp, buf, MAXLINE); // 첫 번째 헤더 라인 읽기

  /* 2) 빈 줄("\r\n") 나올 때까지 반복 → 헤더 전부 소비 */
  while (strcmp(buf, "\r\n"))
  {                                  // 빈 줄은 헤더 끝을 의미
    Rio_readlineb(rp, buf, MAXLINE); // 다음 헤더 라인 읽기
    printf("%s", buf);               // 읽은 헤더 출력(로그용)
  }

  return; // 헤더 읽기 끝
}

int parse_uri(char *uri, char *filename, char *cgiargs)
{
  char *ptr;

  /* 1) 정적 콘텐츠 요청 판단: "cgi-bin"이 없으면 정적 파일 */
  if (!strstr(uri, "cgi-bin"))
  {                        // URI에 cgi-bin이 없으면 정적 요청
    strcpy(cgiargs, "");   // CGI 인자 없음
    strcpy(filename, "."); // 상대 경로 시작 (현재 디렉터리 기준)
    strcat(filename, uri); // 요청된 URI를 경로에 붙임

    if (uri[strlen(uri) - 1] == '/') // URI가 '/'로 끝나면 기본 파일 지정
      strcat(filename, "home.html"); // 디폴트: ./home.html
    return 1;                        // 정적 콘텐츠임을 표시
  }

  /* 2) 동적 콘텐츠 요청 처리: "cgi-bin" 포함된 경우 */
  else
  {                        // CGI 프로그램 실행 요청
    ptr = index(uri, '?'); // '?' 위치 찾기 (쿼리스트링 시작)
    if (ptr)
    {                           // 쿼리 인자가 있으면
      strcpy(cgiargs, ptr + 1); // '?' 뒤를 CGI 인자로 저장
      *ptr = '\0';              // URI를 '?' 이전까지만 남김
    }
    else
      strcpy(cgiargs, ""); // 인자 없으면 빈 문자열

    strcpy(filename, "."); // 현재 디렉터리 기준 경로 시작
    strcat(filename, uri); // CGI 실행 파일 경로 구성
    return 0;              // 동적 콘텐츠임을 표시
  }
}

void serve_static(int fd, char *filename, int filesize)
{
  int srcfd;
  char *srcp, filetype[MAXLINE], buf[MAXBUF];

  /* 1) 응답 헤더 생성 */
  get_filetype(filename, filetype);                          // 파일 확장자 기반 MIME 타입 결정
  sprintf(buf, "HTTP/1.0 200 OK\r\n");                       // 상태 라인
  sprintf(buf, "%sServer: Tiny Web Server\r\n", buf);        // 서버 이름
  sprintf(buf, "%sConnection: close\r\n", buf);              // 연결 종료 명시
  sprintf(buf, "%sContent-length: %d\r\n", buf, filesize);   // 파일 크기
  sprintf(buf, "%sContent-type: %s\r\n\r\n", buf, filetype); // MIME 타입
  Rio_writen(fd, buf, strlen(buf));                          // 헤더 전송
  printf("Response headers:\n");
  printf("%s", buf);

  /* 2) 응답 본문(파일 내용) 전송 */
  srcfd = Open(filename, O_RDONLY, 0);                        // 읽기 전용으로 파일 열기
  srcp = Mmap(0, filesize, PROT_READ, MAP_PRIVATE, srcfd, 0); // 파일을 메모리에 매핑
  Close(srcfd);                                               // 파일 디스크립터 닫기 (매핑은 유지됨)
  Rio_writen(fd, srcp, filesize);                             // 파일 내용 전체를 클라이언트로 전송
  Munmap(srcp, filesize);                                     // 매핑 해제 (자원 정리)
}

void serve_dynamic(int fd, char *filename, char *cgiargs)
{
  char buf[MAXLINE], *emptylist[] = {NULL}; // 인자 없는 execve 호출용 리스트

  /* 1) HTTP 응답의 첫 부분 전송 */
  sprintf(buf, "HTTP/1.0 200 OK\r\n"); // 상태 라인
  Rio_writen(fd, buf, strlen(buf));
  sprintf(buf, "Server: Tiny Web Server\r\n"); // 서버 이름
  Rio_writen(fd, buf, strlen(buf));

  /* 2) 자식 프로세스 생성 → CGI 실행 */
  if (Fork() == 0)
  {                                       // 자식 프로세스 (Child)
    setenv("QUERY_STRING", cgiargs, 1);   // CGI 인자 환경변수로 설정
    Dup2(fd, STDOUT_FILENO);              // 표준출력(stdout)을 클라이언트 소켓으로 연결
    Execve(filename, emptylist, environ); // CGI 프로그램 실행
  }

  /* 3) 부모 프로세스는 자식 종료 대기 */
  Wait(NULL); // 자식이 끝날 때까지 대기 (좀비 방지)
}

/* get_filetype - 파일 이름의 확장자로 MIME 타입 결정 */
void get_filetype(char *filename, char *filetype)
{
  if (strstr(filename, ".html"))
    strcpy(filetype, "text/html");
  else if (strstr(filename, ".gif"))
    strcpy(filetype, "image/gif");
  else if (strstr(filename, ".png"))
    strcpy(filetype, "image/png");
  else if (strstr(filename, ".jpg"))
    strcpy(filetype, "image/jpeg");
  else
    strcpy(filetype, "text/plain");
}
